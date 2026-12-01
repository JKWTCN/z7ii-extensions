/* SPDX-License-Identifier: MIT */
/* Native C 1.70 trap focus, sharing the module capture dispatcher. */
enum {
    RELEASE_SUBSCRIBERS=0xb1869908u, RELEASE_NATIVE=0x103ed471u,
    HALF_DOWN=0x1022aa83u, HALF_UP=0x1022a9edu, FULL_DOWN=0x1022aa5du, FULL_UP=0x1022aa25u,
    AF_RESULT_SLOT=0xb1861434u, AF_RESULT_NATIVE=0x1022bb69u, AF_RESULT_EVENT=0x04270011u,
    AF_REPORT_RESULT=0, AF_REPORT_UNCONFIRMED=0xb4, AF_RESULT_IN_FOCUS=2,
    FOCUS_UNKNOWN=0, FOCUS_LOST, FOCUS_READY,
    FOCUS_MAX_AGE_MS=150, FOCUS_REARM_MS=150, RELEASE_TIMEOUT_MS=500, BATCH_IDLE_TIMEOUT_MS=30000
};

static const unsigned char trap_shot_counts[]={1,2,3,4,5,10,20};
_Static_assert(sizeof(trap_shot_counts)==TRAP_SHOT_OPTIONS,"Trap focus shot options");
static z72_u32 trap_full_owned,trap_submitting_full;
static z72_u32 trap_armed_settings, trap_need_loss, trap_remaining, trap_batch_started;
static z72_u32 trap_focus_lost, trap_focus_lost_since;
static z72_u32 trap_release_started, trap_release_pending, trap_half_owned, trap_accepted, trap_maintenance;
static z72_u32 trap_shutter_half(void) { return WORD(0xb18698e4u); }
static z72_u32 trap_shutter_full(void) { return WORD(0xb18698e8u); }
/* The GPIO callback 1022aaae records SW1, SW2 and AF-ON before posting edges. */
static z72_u32 trap_af_on(void) { return WORD(0xb18698f4u); }

static z72_u32 trap_photo_context(void)
{
    unsigned menu=BYTE(0xb1824f0cu);
    return !WORD(0xb25519b8u) && !(menu>=1 && menu<=3);
}

static z72_u32 trap_photo_view(void)
{
    unsigned output=WORD(0xb181d3a4u)&7u, scene=BYTE(0xb181da91u), review=BYTE(0xb1828174u);
    return trap_photo_context() && !(review>=1 && review<=3) &&
           ((output==1 && scene==0) || (output==4 && scene==2)) && !BYTE(0xb1821b18u);
}

static z72_u32 trap_capture_idle(void)
{
    /* Native shot phase, independent of the remote SDK's half-press ownership. */
    return BYTE(0xb23f6a80u)==2 && !BYTE(0xb23f6a81u);
}

static z72_u32 trap_ready,trap_release_slot;

static z72_u32 trap_capture_active(void)
{
    return LOAD(trap_maintenance);
}

static z72_u32 trap_capture_blocked(void)
{
    return LOAD(enabled) || LOAD(enable_request) || LOAD(enable_servicing) ||
        LOAD(pre_capture_restore_mask) || LOAD(control) || LOAD(in_flight) ||
        LOAD(cycle_done) || LOAD(release_pending) || LOAD(jpeg_sw1_owned) ||
        PIXEL_LOAD(pixel_mode)!=PIXEL_OFF || PIXEL_LOAD(pixel_cal_armed) || pixel_running() ||
        PIXEL_LOAD(pixel_job)==2 || PIXEL_LOAD(pixel_settings_restore_mask);
}

static z72_u32 trap_detection_enabled(z72_u32 options)
{
    if (!(options&TRAP_ENABLED) || !LOAD(trap_ready) || trap_capture_blocked()) return 0;
    switch ((options>>TRAP_START_SHIFT)&TRAP_START_MASK) {
    case TRAP_SHUTTER: return trap_shutter_half();
    case TRAP_AF_ON: return trap_af_on();
    case TRAP_EITHER: return trap_shutter_half() || trap_af_on();
    default: return 1;
    }
}

static void trap_release_half(void)
{
    if (!trap_half_owned || trap_release_pending) return;
    if (!trap_shutter_half()) {
        if (WORD(0xb23f7e70u) || WORD(0xb18698ecu)) return;
        CALL(HALF_UP,void,void)();
    }
    trap_half_owned=0;
}

/* State transitions and shutter calls run on the native input task. */
static void trap_maintain_input(void *unused)
{
    (void)unused;
    z72_u32 now=tick(), options=LOAD(trap_settings);

    if (trap_armed_settings!=options || !trap_photo_context() || trap_capture_blocked()) {
        trap_armed_settings=options;
        trap_focus_lost=trap_need_loss=trap_remaining=0;
    }
    if (!trap_remaining && !trap_detection_enabled(options)) trap_focus_lost=trap_need_loss=0;

    if (trap_release_pending) {
        unsigned phase=BYTE(0xb23f6a80u);
        if (phase>=6 && phase<=10) trap_accepted=1;
        if ((trap_accepted || now-trap_release_started>=RELEASE_TIMEOUT_MS) &&
            !WORD(0xb23f7e70u) && !WORD(0xb18698f0u)) {
#ifdef Z72_SHUTTER_SOUND
            sound_shutter_event(FULL_UP);
#endif
            CALL(FULL_UP,void,void)();
            trap_release_pending=0;
            if (!trap_accepted) trap_remaining=0;
            trap_batch_started=now;
        }
        return;
    }
    if (!trap_remaining) {
        trap_release_half();
        STORE(trap_maintenance,trap_half_owned);
        return;
    }
    if (now-trap_batch_started>=BATCH_IDLE_TIMEOUT_MS) {
        trap_remaining=0;
        trap_release_half();
        return;
    }
    if (!trap_photo_view() || !trap_capture_idle() || WORD(0xb23f7e70u) ||
        (trap_shutter_full() && !LOAD(trap_full_owned))) return;

    if (!trap_shutter_half() && !trap_half_owned) {
        CALL(HALF_DOWN,void,void)();
        trap_half_owned=1;
        if (WORD(0xb23f7e70u)) return;
    }
    --trap_remaining;
    trap_release_started=now;
    trap_release_pending=1;
    trap_accepted=0;
    STORE(trap_submitting_full,1);
#ifdef Z72_SHUTTER_SOUND
    sound_shutter_event(FULL_DOWN);
#endif
    CALL(FULL_DOWN,void,void)();
    STORE(trap_submitting_full,0);
}

static void trap_release_notification(z72_u32 event,const void *argument)
{
    /* Stock input can replay SW2 after an inhibit without going through the dispatcher. */
    if (event==0x0410001bu && LOAD(trap_full_owned) && !LOAD(trap_submitting_full)) return;
    CALL(RELEASE_NATIVE,void,z72_u32,const void *)(event,argument);
}

static z72_u32 trap_shutter_event(z72_u32 callback)
{
    if (callback==FULL_DOWN) {
        if (LOAD(trap_full_owned)) return 1;
        if (trap_remaining || trap_release_pending || (trap_photo_view() && trap_detection_enabled(LOAD(trap_settings)))) {
            if (!LOAD(trap_maintenance) && (PIXEL_LOAD(pixel_full_owned) || LOAD(full_latch))) return 0;
            STORE(trap_full_owned,1);
            return 1;
        }
    } else if (callback==FULL_UP && LOAD(trap_full_owned)) {
        if (!trap_shutter_full()) STORE(trap_full_owned,0);
        return 1;
    } else if (callback==HALF_UP && (trap_remaining || trap_release_pending)) {
        if (!trap_shutter_half()) trap_half_owned=1;
        return 1;
    } else if (callback==HALF_DOWN && trap_half_owned) {
        trap_half_owned=0;
        return 1;
    }
    return 0;
}

struct trap_focus_sample { z72_u32 time, result, options; };

static void trap_consider_focus(const struct trap_focus_sample *sample)
{
    z72_u32 options=LOAD(trap_settings);
    z72_u32 age=tick()-sample->time;

    if (sample->options!=options) return;
    if (trap_armed_settings!=options || !trap_photo_context() || trap_capture_blocked()) {
        trap_armed_settings=options;
        trap_focus_lost=trap_need_loss=trap_remaining=0;
    }
    if (!trap_detection_enabled(options) || !trap_photo_view() || age>FOCUS_MAX_AGE_MS ||
        trap_remaining || trap_release_pending || !trap_capture_idle()) return;
    if (sample->result==FOCUS_LOST) {
        if (!trap_focus_lost) trap_focus_lost_since=sample->time;
        trap_focus_lost=1;
        return;
    }
    if (trap_focus_lost && sample->time-trap_focus_lost_since>=FOCUS_REARM_MS) trap_need_loss=0;
    trap_focus_lost=0;
    if (trap_need_loss || (trap_shutter_full() && !LOAD(trap_full_owned))) return;
    trap_need_loss=1;
    trap_remaining=trap_shot_counts[options>>TRAP_SHOTS_SHIFT];
    trap_batch_started=tick();
    STORE(trap_maintenance,1);
    trap_maintain_input(0);
}

static void trap_native_focus_result(z72_u32 event,const unsigned char *report)
{
    CALL(AF_RESULT_NATIVE,void,z72_u32,const unsigned char *)(event,report);
    z72_u32 options=LOAD(trap_settings);
    if (event!=AF_RESULT_EVENT || !report || !(options&TRAP_ENABLED) || !LOAD(trap_ready)) return;
    z72_u32 unconfirmed=*(const z72_u32 *)(report+AF_REPORT_UNCONFIRMED);

    /* CONTAF 10220028 maps its measured states 1/3 to report code 2.
     * It inverts the independent confirmation from 1022010c at +b4.
     * 1022b9bc takes its focus-lock path on code 2. */
    unsigned native_result=report[AF_REPORT_RESULT],result=FOCUS_UNKNOWN;
    if (native_result==AF_RESULT_IN_FOCUS && !unconfirmed) result=FOCUS_READY;
    else if (native_result<=AF_RESULT_IN_FOCUS && unconfirmed==1) result=FOCUS_LOST;
    if (result==FOCUS_UNKNOWN) return;
    const struct trap_focus_sample sample={tick(),result,options};
    CALL(0x10228d3bu,void,void (*)(const struct trap_focus_sample *),const void *,z72_u32)
        (trap_consider_focus,&sample,sizeof(sample));
}

static void trap_timer(void *arg)
{
    (void)arg;
    for (;;) {
        z72_u32 enabled=LOAD(trap_settings)&TRAP_ENABLED;
        if (LOAD(trap_ready) && (enabled || LOAD(trap_maintenance)))
            CALL(0x10228d59u,void,void (*)(void *),const void *,z72_u32)(trap_maintain_input,0,0);
        CALL(0x103dc539u,void,z72_u32)(enabled ? 10 : 80);
    }
}

static z72_u32 trap_focus_ready(void)
{
    unsigned subscribers=BYTE(0xb18698cdu);
    if (WORD(AF_RESULT_SLOT)!=AF_RESULT_NATIVE || subscribers>2) return 0;
    for (unsigned i=0;i<subscribers;++i) {
        unsigned address=RELEASE_SUBSCRIBERS+4*i;
        if (WORD(address)==RELEASE_NATIVE) {
            trap_release_slot=address;
            return 1;
        }
    }
    return 0;
}

static void trap_focus_install(void)
{
    if (WORD(INPUT_SLOT)!=(z72_u32)input_dispatch || WORD(AF_RESULT_SLOT)!=AF_RESULT_NATIVE ||
        WORD(trap_release_slot)!=RELEASE_NATIVE) return;

    static _Alignas(4) unsigned char descriptor[28];
    static z72_u32 task[8];
    const unsigned char *stock=CALL(0x103d3dffu,const unsigned char *,z72_u32)(0x1000d);
    for (unsigned i=0;i<sizeof(descriptor);++i) descriptor[i]=stock[i];
    descriptor[0]=1;
    *(z72_u32 *)(descriptor+8)=8192;
    *(unsigned short *)(descriptor+26)=0;
    CALL(0x103dc46bu,int,void *,void (*)(void *),void *)(task,trap_timer,descriptor);
    if ((int)task[0]<=0 || CALL(0x103606dfu,z72_u32,void *)(task)) return;

    STORE(trap_settings,z72_config_current.trap_focus);
    STORE(WORD(trap_release_slot),(z72_u32)trap_release_notification);
    STORE(WORD(AF_RESULT_SLOT),(z72_u32)trap_native_focus_result);
    STORE(trap_ready,1);
}
