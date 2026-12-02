/* SPDX-License-Identifier: MIT */
#include "movie_raw_source.h"
#include "movie_raw.h"
#include "movie_slow_shutter.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define HALF(a) (*(const volatile unsigned short *)(a))
#define BYTE(a) (*(const volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#include "movie_slow_shutter_dispatch.h"

enum {
    MOVIE_TV=0x020cu, MOVIE_MODE=0x168cu, RECORDED_MS=0xb1f58f44u,
    MOVIE_SIZE=0x0c01u, MOVIE_RATE=0x0c02u, MOVIE_SLOW_MOTION=0x0c03u, MOVIE_AREA=0x0c3du,
    SHOOTING_MODE=0xb25519b8u, SENSOR=0xb18a769cu, SENSOR_PERIOD=0xb2b36684u,
    FPS_NUM=0xb1f5995cu, FPS_DEN=0xb1f59960u,
    SENSOR_STATE=0xb1868510u, SENSOR_EVENTS=0xb23ed628u, TIMING_EVENT=0x10u,
    SENSOR_REQUEST=0xb23ed6e8u, NATIVE_TIMING=0x102d9acfu,
    ENCODER_SLOT=0xb1f58dfcu, ENCODER_NATIVE=0x10485e77u, ENCODER_ARGS=0xb1f58e50u,
    DIAL_ACTIVE=0xb1811ef8u,
    CODEC_RETIRED=0xb1808da8u,
    TV_30=120u, TV_25=112u, TV_20=104u, TV_15=96u, TV_13=88u, TV_10=80u, TV_8=72u,
    TV_6=64u, TV_5=56u, TV_4=48u, TV_3=40u, TV_2_5=32u, TV_2=24u,
    TV_1_6=16u, TV_1_3=8u, TV_1=0u, TV_UNIT=192u, NO_SLOW_TV=0xffffffffu,
    RANGE_CAPACITY=109u, EXTRA_SPEEDS=14u, UHD_EXTRA_SPEEDS=7u
};
enum { IDLE, APPLY, RESTORE };
enum { CAPTURE_FAILED, CAPTURE_FINISHED, CAPTURE_RESTORE_FAILED };
enum { CAPTURE_IDLE, CAPTURE_REQUESTED, CAPTURE_RUNNING };
struct shutter_range {
    u32 property, flags, count;
    u32 *values;
};

struct movie_format {
    u32 size, encoder_size, raw_type, raw_width, raw_height, raw_stride;
    u32 width, height, stride, rows, crop_x, uv_offset, slot_bytes;
    u32 extra_speeds, min_buffers, max_buffers, copy_ms;
};
static const struct movie_format hd={
    1u,1u,RAW_TYPE,RAW_WIDTH,RAW_HEIGHT,RAW_STRIDE,
    1920u,1080u,1920u,1088u,0u,0x1ffe00u,0x339800u,
    EXTRA_SPEEDS,8u,9u,35u
};
static const struct movie_format uhd={
    2u,0u,0x10u,3826u,2158u,5744u,
    3840u,2160u,3984u,2176u,128u,0x848700u,0xc6cc00u,
    UHD_EXTRA_SPEEDS,2u,2u,160u
};

struct movie_rate {
    const struct movie_format *format;
    u32 setting, encoder, numerator, denominator, period_us, stock_tv;
};
static const struct movie_rate movie_rates[]={
    {&hd,5u,3u,25000u,1000u,40000u,891u}, {&hd,6u,4u,24000u,1001u,41708u,880u},
    {&uhd,5u,3u,25000u,1000u,40000u,891u}, {&uhd,6u,4u,24000u,1001u,41708u,880u},
    {&uhd,4u,2u,30000u,1001u,33367u,942u}
};
static const u32 extra_speeds[EXTRA_SPEEDS]={
    TV_1,TV_1_3,TV_1_6,TV_2,TV_2_5,TV_3,TV_4,TV_5,TV_6,TV_8,TV_10,TV_13,TV_15,TV_20
};
static const struct movie_rate *clip_rate,*range_rate;
static u32 clip_tv;

static u32 task_control[8], task_descriptor[7], enabled, capture, capture_fault;
static u32 stock_values[RANGE_CAPACITY], stock_flags, stock_count, added_speeds;
static int worker_running, sensor_prepared;
static struct {
    u32 phase, unit, tv;
    u32 slow_status, restored, slow_started;
} timing;
static u32 codec_state, codec_input_mode;

static u32 tick(void) { return CALL(0x1062e59du,u32,void)(); }
static void sleep_ms(u32 ms) { CALL(0x103dc539u,void,u32)(ms); }
static u32 property(u32 id) { return CALL(0x10634177u,u32,u32)(id); }

static int manual_movie(void)
{
    return WORD(SHOOTING_MODE)==1u && property(MOVIE_MODE)==1u &&
           CALL(0x10779877u,u32,void)()==1u;
}

static const struct movie_rate *supported_settings(void)
{
    u32 (*setting)(u32)=(void *)0x1063c7d5u;
    if (!manual_movie() || z72_raw_video_enabled() || setting(MOVIE_SLOW_MOTION) || setting(MOVIE_AREA)!=4u) return 0;
    const u32 size=setting(MOVIE_SIZE), rate=setting(MOVIE_RATE);
    for (u32 i=0;i<sizeof(movie_rates)/sizeof(movie_rates[0]);++i)
        if (movie_rates[i].format->size==size && movie_rates[i].setting==rate) return &movie_rates[i];
    return 0;
}

static int recording(void)
{
    const u32 encoder=BYTE(RAW_ENCODER_PHASE);
    return BYTE(RAW_MOVIE_PHASE)==1u && (encoder==1u || encoder==2u);
}

static int sensor_mode_matches(const struct movie_rate *rate)
{
    const u32 mode=BYTE(SENSOR);
    return (rate->format==&hd ? mode==9u : mode==6u || mode==7u) &&
           BYTE(SENSOR+0x5au)==rate->setting && BYTE(SENSOR+0x5bu)==0u;
}

static int target_sensor(void)
{
    const u32 num=WORD(FPS_NUM), den=WORD(FPS_DEN);
    const struct movie_format *format=clip_rate->format;
    return (clip_rate->setting==5u ? den && den<=0xffffffffu/25u && num==25u*den :
            num==clip_rate->numerator && den==clip_rate->denominator) &&
           sensor_mode_matches(clip_rate) && z72_raw_geometry_matches(format->raw_type,2u,
               format->raw_width,format->raw_height,format->raw_stride);
}

static int target_recording(void)
{
    return recording() && target_sensor() && manual_movie();
}

static u32 slow_selection(void)
{
    u32 tv;
    if (!CALL(0x101017d9u,int,u32,u32 *)(MOVIE_TV,&tv)) return NO_SLOW_TV;
    return tv<=TV_20 && !(tv&7u) ? tv : NO_SLOW_TV;
}

#include "movie_slow_shutter_hud.h"

static int vfr_arm(u32 audio_mode);
static int vfr_active(void);
static void vfr_encoder_task(u32 events);
static u32 vfr_setup_failed;

static void encoder_task(u32 events)
{
    if (events==1u && !BYTE(RAW_ENCODER_PHASE) && !WORD(PENDING_STOP) &&
        __atomic_load_n(&enabled,__ATOMIC_ACQUIRE) &&
        __atomic_load_n(&capture,__ATOMIC_ACQUIRE)==CAPTURE_IDLE &&
        !BYTE(ENCODER_ARGS+0x64u) && BYTE(ENCODER_ARGS+0x65u)==1u &&
        !BYTE(ENCODER_ARGS+0x58u) && !WORD(ENCODER_ARGS+0x70u)) {
        const struct movie_rate *rate=supported_settings();
        const u32 tv=slow_selection();
        const u32 audio_mode=BYTE(ENCODER_ARGS+0x69u);
        const int vfr_audio=audio_mode==1u || audio_mode==2u;
        if (rate && tv<=extra_speeds[rate->format->extra_speeds-1u] &&
            (rate->setting!=4u || vfr_audio) &&
            BYTE(ENCODER_ARGS+0x66u)==rate->format->encoder_size && BYTE(ENCODER_ARGS+0x67u)==rate->encoder &&
            __atomic_load_n(&range_rate,__ATOMIC_ACQUIRE)==rate) {
            /* 104862AA filled the private copy that 10485CB4 consumes next. */
            clip_rate=rate;
            clip_tv=tv;
            const int variable=rate->format==&uhd && vfr_audio &&
                (rate->setting==4u || (rate->setting==5u && tv==TV_2));
            vfr_setup_failed=variable && !vfr_arm(audio_mode);
            if (!vfr_setup_failed)
                *(volatile unsigned char *)(ENCODER_ARGS+0x65u)=0;
            __atomic_store_n(&capture,CAPTURE_REQUESTED,__ATOMIC_RELEASE);
        }
    }
    if (vfr_active()) {
        vfr_encoder_task(events);
        return;
    }
    CALL(ENCODER_NATIVE,void,u32)(events);
}

static int install_encoder(void)
{
    if (WORD(ENCODER_SLOT)==(u32)encoder_task) return 1;
    u32 expected=ENCODER_NATIVE;
    return __atomic_compare_exchange_n((volatile u32 *)ENCODER_SLOT,&expected,(u32)encoder_task,
                                       0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}

static void uninstall_encoder(void)
{
    u32 own=(u32)encoder_task;
    __atomic_compare_exchange_n((volatile u32 *)ENCODER_SLOT,&own,ENCODER_NATIVE,
                                0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}

static int read_range(struct shutter_range *range,u32 *values)
{
    *range=(struct shutter_range){0,0,0,values};
    return CALL(0x101011f5u,int,u32,struct shutter_range *,u32)(MOVIE_TV,range,RANGE_CAPACITY*4u) &&
        range->property==MOVIE_TV && range->values==values && range->count && range->count<=RANGE_CAPACITY;
}

static u32 write_range(const struct shutter_range *range)
{
    return CALL(0x1010142fu,u32,const struct shutter_range *)(range);
}

static int owns_range(const struct shutter_range *range)
{
    if (!stock_count || !added_speeds || range->flags!=stock_flags || range->count!=stock_count+added_speeds) return 0;
    for (u32 i=0;i<added_speeds;++i)
        if (range->values[i]!=extra_speeds[i]) return 0;
    for (u32 i=0;i<stock_count;++i)
        if (range->values[i+added_speeds]!=stock_values[i]) return 0;
    return 1;
}

static int install_timing(void);
static void uninstall_timing(void);

static void sync_range(void)
{
    if (BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE)) return;
    const int on=__atomic_load_n(&enabled,__ATOMIC_ACQUIRE);
    if (!on && !stock_count) {
        if (WORD(ENCODER_SLOT)==(u32)encoder_task) uninstall_encoder();
        uninstall_timing();
        return;
    }
    const struct movie_rate *rate=on && !__atomic_load_n(&capture_fault,__ATOMIC_ACQUIRE) ?
        supported_settings() : 0;
    const int uhd30=rate && rate->setting==4u;
    const u32 extra=rate ? rate->format->extra_speeds : 0u;
    u32 values[RANGE_CAPACITY];
    struct shutter_range live;
    if (!read_range(&live,values)) return;
    const int own=owns_range(&live);
    const int eligible=own || (!live.flags && (values[0]==TV_25 || (uhd30 && values[0]==TV_30)) &&
                               live.count<=RANGE_CAPACITY-extra);
    /* The native range listener discards notifications while the dial task is inactive. */
    if (rate && eligible && (!own || added_speeds!=extra) && !WORD(DIAL_ACTIVE)) return;
    if (!rate || !eligible || (own && added_speeds!=extra) || !install_timing() || !install_encoder()) {
        if (stock_count && slow_selection()!=NO_SLOW_TV) {
            const u32 stock_tv=own ? stock_values[0] : values[0];
            CALL(0x106342dfu,u32,u32,u32)(MOVIE_TV,stock_tv>=TV_25 ? stock_tv : TV_25);
            if (slow_selection()!=NO_SLOW_TV) return;
        }
        const struct shutter_range stock={MOVIE_TV,stock_flags,stock_count,stock_values};
        if (own && !write_range(&stock)) return;
        __atomic_store_n(&range_rate,0,__ATOMIC_RELEASE);
        stock_count=added_speeds=0;
        uninstall_encoder();
        uninstall_timing();
    } else if (own) {
        __atomic_store_n(&range_rate,rate,__ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&range_rate,0,__ATOMIC_RELEASE);
        for (u32 i=0;i<live.count;++i) {
            if (values[i]<TV_25) return;
            stock_values[i]=values[i];
        }
        stock_flags=live.flags;
        stock_count=live.count;
        for (u32 i=live.count;i>0;--i) values[i+extra-1u]=values[i-1u];
        for (u32 i=0;i<extra;++i) values[i]=extra_speeds[i];
        live.count+=extra;
        if (write_range(&live)) {
            added_speeds=extra;
            __atomic_store_n(&range_rate,rate,__ATOMIC_RELEASE);
        }
    }
}

static int stock_period(u32 period)
{
    return period>=clip_rate->period_us-50u && period<=clip_rate->period_us+50u;
}

static int slow_period(u32 period)
{
    if (clip_tv>=TV_15) return period>=66500u && period<=67000u;
    if (clip_tv>=TV_8) return period>=133200u && period<=134000u;
    if (clip_tv>=TV_4) return period>=266500u && period<=267500u;
    if (clip_tv==TV_3) return period>=316700u && period<=317400u;
    if (clip_tv==TV_2_5) return period>=400100u && period<=400800u;
    if (clip_tv==TV_2) return period>=500200u && period<=501000u;
    if (clip_tv==TV_1_6) return period>=633500u && period<=634500u;
    if (clip_tv==TV_1_3) return period>=800300u && period<=801300u;
    return period>=1000500u && period<=1001500u;
}

static u32 frame_period(u32 count,u32 line)
{
    /* The native frame count is a word. These bounds keep the product in 32 bits. */
    return count<0x40000u && line<0x4000u ? count*line/72u : 0u;
}

static u32 measured_period(void)
{
    return frame_period(WORD(SENSOR+0x94u),HALF(SENSOR+0x9cu));
}

#include "movie_slow_shutter_frames.h"
#include "movie_slow_shutter_vfr.h"

static int valid_event_target(const struct movie_rate *rate)
{
    const u32 state=BYTE(SENSOR_STATE+5u);
    return sensor_mode_matches(rate) && !WORD(PENDING_STOP) && state!=1u && state!=2u &&
           !WORD(SENSOR_STATE+0x90u) &&
           (int)WORD(SENSOR_EVENTS+0x20u)>0 && BYTE(SENSOR_REQUEST+0x24u)==rate->setting &&
           BYTE(SENSOR_REQUEST+0x38u)==0u;
}

static int same_tv(u32 unit,u32 tv)
{
    return unit && unit<0x8000u && (int)tv>0 &&
           CALL(0x1026dc3bu,int,u32,u32,u32,u32)(unit,tv,timing.unit,timing.tv);
}

static int slow_tv(u32 unit,u32 tv,u32 setting)
{
    return unit && unit<0x8000u && (int)tv>=0 &&
        CALL(0x1026dc3bu,int,u32,u32,u32,u32)(unit,tv,TV_UNIT,setting*8u);
}

static u32 live_timing(const volatile u32 *request)
{
    const u32 phase=__atomic_load_n(&timing.phase,__ATOMIC_ACQUIRE);
    const struct movie_rate *rate=phase ? clip_rate : __atomic_load_n(&range_rate,__ATOMIC_ACQUIRE);
    u32 copy[0x3cu/4u];
    int applying=0;
    const u32 selected=rate && (u32)request==SENSOR_REQUEST &&
        WORD(SHOOTING_MODE)==1u && valid_event_target(rate) ? slow_selection() : NO_SLOW_TV;
    if (selected!=NO_SLOW_TV) {
        applying=phase==APPLY && selected==clip_tv && recording() && target_sensor() &&
                 !__atomic_load_n(&output.failed,__ATOMIC_ACQUIRE);
        /* The native dispatcher owns the pending request. Change Tv in a private
         * copy, leaving the producer's request and comparison cache intact. */
        for (u32 i=0;i<sizeof(copy)/sizeof(copy[0]);++i) copy[i]=request[i];
        int stable=1;
        for (u32 i=0;i<sizeof(copy)/sizeof(copy[0]);++i) stable&=copy[i]==request[i];
        if (stable && (copy[0x24u/4u]&255u)==rate->setting && !(copy[0x38u/4u]&255u) &&
            (slow_tv(copy[2]&0xffffu,copy[3],selected) ||
             (phase && slow_tv(copy[2]&0xffffu,copy[3],clip_tv)) ||
             (applying && same_tv(copy[2]&0xffffu,copy[3]))) &&
            __atomic_load_n(&timing.phase,__ATOMIC_ACQUIRE)==phase && slow_selection()==selected) {
            /* Keep the stock cadence until the encoder is ready and during restore. */
            const u32 unit=applying || !phase ? TV_UNIT : timing.unit;
            copy[2]=(copy[2]&0xffff0000u)|unit;
            copy[3]=applying ? clip_tv*8u : phase ? timing.tv : rate->stock_tv;
            request=copy;
        } else applying=0;
    }
    if (applying) __atomic_store_n(&timing.slow_started,1u,__ATOMIC_RELEASE);
    const u32 rc=CALL(NATIVE_TIMING,u32,const volatile u32 *)(request);
    if (applying) {
        __atomic_store_n(&timing.slow_status,rc,__ATOMIC_RELAXED);
    } else if (phase==RESTORE) {
        __atomic_store_n(&timing.restored,!rc,__ATOMIC_RELEASE);
    }
    return rc;
}

static void sensor_task(u32 events)
{
    const u32 phase=__atomic_load_n(&timing.phase,__ATOMIC_ACQUIRE);
    /* These bits can be delivered together with the regular timing event. */
    if ((phase || __atomic_load_n(&range_rate,__ATOMIC_ACQUIRE)) &&
        (events&TIMING_EVENT) && !(events&~0x1eu)) {
        CALL((u32)(sensor_dispatch+2)|1u,void,u32)(events);
        return;
    }
    CALL(SENSOR_TASK,void,u32)(events);
}

static int install_timing(void)
{
    if (WORD(SENSOR_SLOT)==(u32)sensor_task) return 1;
    if (WORD(SENSOR_SLOT)!=SENSOR_TASK) return 0;
    if (!sensor_prepared) {
        if (!build_sensor_dispatch((u32)live_timing)) return 0;
        sensor_prepared=1;
    }
    u32 expected=SENSOR_TASK;
    return __atomic_compare_exchange_n((volatile u32 *)SENSOR_SLOT,&expected,(u32)sensor_task,
                                       0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}

static void uninstall_timing(void)
{
    u32 own=(u32)sensor_task;
    __atomic_compare_exchange_n((volatile u32 *)SENSOR_SLOT,&own,SENSOR_TASK,
                                0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}

static u32 post_timing(void)
{
    if (WORD(SENSOR_SLOT)!=(u32)sensor_task || !valid_event_target(clip_rate)) return 0xffffffffu;
    return CALL(0x103606e5u,u32,u32,u32)(SENSOR_EVENTS,TIMING_EVENT);
}

static int video_stalled(void)
{
    /* Read the producer's timestamp before sampling the shared clock. */
    const u32 last=__atomic_load_n(&output.last_frame_ms,__ATOMIC_ACQUIRE);
    const int timeout=clip_tv>=TV_2_5 ? 500 : clip_tv==TV_2 ? 700 :
        clip_tv==TV_1_6 ? 850 : clip_tv==TV_1_3 ? 1000 : 1250;
    return (int)(tick()-last)>timeout &&
        last==__atomic_load_n(&output.last_frame_ms,__ATOMIC_ACQUIRE);
}

static int wait_for_video(u32 duration, int slow)
{
    const u32 start=tick();
    u32 last_check=start-100u;
    int saw_slow=0;
    do {
        const u32 now=tick();
        if (!target_recording()) return 0;
        if (slow) {
            if (HALF(SENSOR+0x0cu)==TV_UNIT && WORD(SENSOR+0x10u)==clip_tv*8u && slow_period(measured_period()))
                saw_slow=1;
            if (__atomic_load_n(&output.failed,__ATOMIC_ACQUIRE) ||
                WORD(GRAPH_SLOT)!=(u32)video_graph || !owns_codec() || !codec_accepts_input() ||
                (vfr_active() && !vfr_owns_hooks())) return 0;
            if (now-start>=650u &&
                (!saw_slow || video_stalled())) return 0;
        }
        if (now-last_check>=100u) {
            last_check=now;
            if (slow_selection()!=clip_tv) return 0;
        }
        sleep_ms(10);
    } while (!duration || tick()-start<duration);
    return 1;
}

static int run_capture(void)
{
    const int variable=vfr_active();
    if (!variable) CALL(0x10361035u,void,void *,u32)(&output,sizeof(output));
    timing.slow_status=0xffffffffu;
    timing.restored=timing.slow_started=0;
    if (vfr_setup_failed) return CAPTURE_FAILED;
    const u32 armed_ms=tick();
    while (!target_recording() && tick()-armed_ms<3000u) sleep_ms(20);
    if (!target_recording() || slow_selection()!=clip_tv) return CAPTURE_FAILED;

    /* The recording phases can be set before the encoder produces frames. */
    const u32 start=tick();
    while (target_recording() && WORD(RECORDED_MS)<1000u && tick()-start<3000u) sleep_ms(20);
    const u32 recorded=WORD(RECORDED_MS), retired=WORD(CODEC_RETIRED);
    if (!target_recording() || recorded<1000u || !wait_for_video(300u,0) ||
        !target_recording() || WORD(RECORDED_MS)<=recorded) return CAPTURE_FAILED;
    const u32 ready_ms=WORD(RECORDED_MS);
    codec_state=BYTE(CODEC_STATE);
    codec_input_mode=BYTE(CODEC_INPUT_MODE);
    const u32 codec_slot=codec_handler_slot();
    if (codec_input_mode || WORD(CODEC_RETIRED)<retired+3u || !codec_accepts_input() ||
        !codec_slot || WORD(codec_slot)!=CODEC_NOTICE || (!variable && !allocate_repeats()))
        return CAPTURE_FAILED;
    if (!target_recording() || WORD(RECORDED_MS)<ready_ms ||
        !install_timing() || !install_graph() || !install_codec()) return CAPTURE_FAILED;
    __atomic_store_n(&output.enabled,1u,__ATOMIC_RELEASE);
    if (!wait_for_video(400u,0) || !target_recording() ||
        __atomic_load_n(&output.graph_frames,__ATOMIC_ACQUIRE)<3u ||
        __atomic_load_n(&output.failed,__ATOMIC_ACQUIRE) || WORD(GRAPH_SLOT)!=(u32)video_graph ||
        !owns_codec() || !codec_accepts_input() || WORD(RECORDED_MS)<=ready_ms) return CAPTURE_FAILED;

    timing.unit=HALF(SENSOR+0x0cu);
    timing.tv=WORD(SENSOR+0x10u);
    if (!valid_event_target(clip_rate) || !stock_period(WORD(SENSOR_PERIOD)) ||
        !stock_period(measured_period()) || !timing.unit || timing.unit>=0x8000u ||
        (int)timing.tv<=0 || (!same_tv(HALF(SENSOR_REQUEST+8u),WORD(SENSOR_REQUEST+12u)) &&
        !slow_tv(HALF(SENSOR_REQUEST+8u),WORD(SENSOR_REQUEST+12u),clip_tv))) return CAPTURE_FAILED;

    __atomic_store_n(&timing.phase,APPLY,__ATOMIC_RELEASE);
    const int posted=!post_timing();
    if (posted) wait_for_video(0u,1);
    const int still_recording=recording() && BYTE(RAW_ENCODER_PHASE)==1u && !WORD(PENDING_STOP);
    const int failed=__atomic_load_n(&output.failed,__ATOMIC_ACQUIRE) ||
        WORD(GRAPH_SLOT)!=(u32)video_graph || !posted;

    const u32 restore_start=tick();
    __atomic_store_n(&timing.phase,RESTORE,__ATOMIC_RELEASE);
    int restored=0;
    u32 last_post=restore_start-250u;
    const u32 restore_timeout=clip_tv==TV_1 ? 1250u : 1000u;
    do {
        const u32 now=tick();
        if ((__atomic_load_n(&timing.restored,__ATOMIC_ACQUIRE) || !recording()) &&
            sensor_mode_matches(clip_rate) && stock_period(measured_period()) &&
            (slow_selection()==NO_SLOW_TV || same_tv(HALF(SENSOR+0x0cu),WORD(SENSOR+0x10u)))) {
            restored=1;
            break;
        }
        if (now-last_post>=250u && valid_event_target(clip_rate)) {
            post_timing();
            last_post=now;
        }
        if (!BYTE(RAW_MOVIE_PHASE) && !BYTE(RAW_ENCODER_PHASE) && !sensor_mode_matches(clip_rate)) break;
        sleep_ms(20);
    } while (tick()-restore_start<restore_timeout);
    __atomic_store_n(&timing.phase,IDLE,__ATOMIC_RELEASE);
    if (__atomic_load_n(&timing.slow_started,__ATOMIC_ACQUIRE) && !restored)
        return CAPTURE_RESTORE_FAILED;
    if (failed || still_recording || __atomic_load_n(&timing.slow_status,__ATOMIC_RELAXED) ||
        !(variable ? __atomic_load_n(&output.slow_frame,__ATOMIC_ACQUIRE) :
          __atomic_load_n(&output.repeated,__ATOMIC_ACQUIRE))) return CAPTURE_FAILED;
    return CAPTURE_FINISHED;
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (__atomic_load_n(&capture,__ATOMIC_ACQUIRE)==CAPTURE_REQUESTED) {
            __atomic_store_n(&capture,CAPTURE_RUNNING,__ATOMIC_RELEASE);
            int result=run_capture();
            __atomic_store_n(&output.enabled,0u,__ATOMIC_RELEASE);
            while (BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE) ||
                   __atomic_load_n(&output.active,__ATOMIC_ACQUIRE)) sleep_ms(50);
            uninstall_graph();
            uninstall_codec();
            if (repeat_count && !release_repeats()) result=CAPTURE_RESTORE_FAILED;
            if (vfr_active() && !__atomic_load_n(&vfr.mux_written,__ATOMIC_ACQUIRE) && result==CAPTURE_FINISHED) result=CAPTURE_FAILED;
            if (result==CAPTURE_RESTORE_FAILED) __atomic_store_n(&capture_fault,1u,__ATOMIC_RELEASE);
            if (result!=CAPTURE_FINISHED && slow_selection()!=NO_SLOW_TV)
                CALL(0x106342dfu,u32,u32,u32)(MOVIE_TV,stock_count ? stock_values[0] : TV_25);
            __atomic_store_n(&vfr.active,0u,__ATOMIC_RELEASE);
            vfr_release_tables();
            __atomic_store_n(&capture,CAPTURE_IDLE,__ATOMIC_RELEASE);
        }
        sync_range();
        sleep_ms(40u);
    }
}

static int start_worker(void)
{
    if (worker_running) return 1;
    if (!(int)task_control[0]) {
        const u32 *source=CALL(0x103d3dffu,const u32 *,u32)(0x10005u);
        const u32 address=(u32)source;
        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(task_descriptor)) ||
            (address>=0xb1800000u && address<=0xb5f00000u-sizeof(task_descriptor)))) return 0;
        for (u32 i=0;i<7u;++i) task_descriptor[i]=source[i];
        task_descriptor[0]=(task_descriptor[0]&~255u)|2u;
        task_descriptor[2]=8192u;
        task_descriptor[6]&=0xffffu;
        CALL(0x103dc46bu,int,void *,void (*)(void *),void *)(task_control,worker,task_descriptor);
    }
    worker_running=(int)task_control[0]>0 && !CALL(0x103606dfu,int,void *)(task_control);
    return worker_running;
}

static int slow_shutter_ready(void)
{
    return WORD(0x11901f2cu)==SHOOTING_MODE && HALF(NATIVE_TIMING&~1u)==0xe92du &&
        HALF(0x103606e4u)==0x3020u && WORD(0x101011f4u)==0x4615b538u &&
        HALF(0x101017d8u)==0xb538u && HALF(0x1010142eu)==0xb508u &&
        HALF(0x106342deu)==0xb510u && shutter_hud_ready();
}

int z72_slow_shutter_set(u32 on,int persist)
{
    if (BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE) ||
        (on && (!slow_shutter_ready() || __atomic_load_n(&capture_fault,__ATOMIC_ACQUIRE) ||
                !start_worker())) || (persist && !z72_slow_shutter_save_settings(on))) return 0;
    __atomic_store_n(&enabled,on,__ATOMIC_RELEASE);
    return 1;
}

u32 z72_slow_shutter_enabled(void)
{
    return __atomic_load_n(&enabled,__ATOMIC_ACQUIRE);
}

void z72_slow_shutter_install(u32 mux_task,void (*audio_task)(u32))
{
    vfr_mux_task=mux_task;
    vfr_audio_next=audio_task;
}
