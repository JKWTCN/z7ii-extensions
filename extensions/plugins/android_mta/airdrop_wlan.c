/* SPDX-License-Identifier: MIT */
#include "airdrop_wlan.h"
#include "airdrop_shared.h"
#include "diagnostics.h"
#include "photo_capture_state.h"
#include "wireless.h"
#include "wireless_offsets.h"

typedef z72_u32 u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define WORD(a) (*(const volatile u32 *)(a))
#define HALF(a) (*(const volatile unsigned short *)(a))
#define BYTE(a) (*(const volatile unsigned char *)(a))

/* C 1.70 clients that every wireless feature shares. Each takes a request and
 * a callback, returns 1 when queued, and later reports 1 for success. The
 * power client serves Wi-Fi and Bluetooth, so its off request can cut off
 * another user. */
enum { POWER_CLIENT=0x1047b373u, OPEN_CLIENT=0x1047b475u, CLOSE_CLIENT=0x1047b4efu };
enum { POWER_REPLY=0x040b0001u, OPEN_REPLY=0x040b0002u, CLOSE_REPLY=0x040b0003u };
enum { CLIENTS=0xb2aa2b0cu, POWER=0xb1811db4u, PAIRING=0xb2aa2504u, WIRE=0xb25eaee0u,
       MODE=0xb297ad58u, USERS=0xb297ad6cu, OPERATION=0xb297ad71u,
       PC_LINK=0xb29a198cu, PTP=0xb2989638u, COMPLETION=0xb1f7cba0u };
enum { UNKNOWN=0xffffffffu };
/* The controller's state byte at POWER has one bit for each radio. */
enum { BLUETOOTH=1, WIFI=2 };

enum { CHECKING=1, POWERING, POWERED, STARTING, RUNNING, STOPPING, STOPPED, UNPOWERING, FINISHED };
enum { NO_ERROR, ERR_CODE, ERR_BUSY, ERR_CAMERA, ERR_SUBMIT, ERR_REPLY, ERR_SHARED, ERR_STATE,
       ERR_IMAGE, ERR_LOST };
static struct {
    /* wait_for has the bits of busy, and above them those of camera, that
     * delayed the start. */
    u32 stage,error,wait_ms,wait_for,busy,camera,flags,submit,reply,image;
    u32 power_ms,bluetooth_ms,start_ms,stop_ms,bluetooth_off_ms,off_ms;
} report;
static struct {
    volatile struct airdrop_radio_state *area;
    u32 epoch,flags_before,on_tick,off_tick,fresh_tick,cable;
    u32 event,result,foreign; /* The controller's last completion. */
    u32 radios; /* The radios that this job has started. */
    int usb,lost;
} job;
static u32 expected,replied,replied_at,reply_event,reply_result;

static u32 now(void) { return CALL(0x1062e59du,u32,void)(); }
static void store(u32 *word,u32 value) { __atomic_store_n(word,value,__ATOMIC_RELEASE); }
static u32 load(const u32 *word) { return __atomic_load_n(word,__ATOMIC_ACQUIRE); }

static u32 stamp(void)
{
    CALL(0x1034fa29u,void,const volatile void *,u32)(job.area,64);
    return job.area->stamp;
}

static void request_image(u32 value)
{
    job.area->request=value;
    CALL(0x1034f9edu,void,volatile void *,u32)(&job.area->request,64);
}

static int fail(u32 error)
{
    if (!report.error) report.error=error;
    return 0;
}

/* The radio may be left on, or in use by someone else. */
static int lose(u32 error)
{
    job.lost=1;
    return fail(error);
}

/* Exact C 1.70 code and data for each address this file relies on. */
static int code_present(void)
{
    static const u32 words[][2]={
        {0x1047b474u,0x41f0e92du},{0x1047b478u,0x460e0007u},{0x1047b4f0u,0x000741f0u},
        {0x1047aa20u,0x4ff0e92du},{0x1048d14cu,0x41f0e92du},{0x1048cb24u,0x4cbeb570u},
        {0x1047b374u,0x000741f0u},{0x1047b378u,0xf04f460eu},{0x1047b37cu,0xd00d0500u},
        {0x1047b5f0u,CLIENTS},{0x1047b600u,0u-POWER_REPLY},{0x1047b608u,0x1047b347u},
        {0x1047a374u,0x22017800u},{0x1048d034u,0xb5384991u},
        {0x104345d8u,WIRE},{0x1048ce20u,POWER},{0x10738f68u,0xb2989660u},{0x10737a7cu,0xb188ac60u}
    };
    static const u32 halves[][2]={
        {0x1047b480u,0xd011u},{0x1047b4eeu,0xe92du},{0x1047b4fau,0xd015u},{0x1047b372u,0xe92du},
        {0x1047a372u,0xb508u},{0x1048d086u,0xb538u},{0x1048d088u,0x2400u}
    };
    for (u32 i=0;i<sizeof(words)/sizeof(*words);++i) if (WORD(words[i][0])!=words[i][1]) return 0;
    for (u32 i=0;i<sizeof(halves)/sizeof(*halves);++i) if (HALF(halves[i][0])!=halves[i][1]) return 0;
    return 1;
}

/* Every other user of the wireless hardware shows up in one of these. */
static u32 others(void)
{
    const int bluetooth=job.radios&BLUETOOTH;
    u32 bits=0;
    if (BYTE(MODE) || WORD(USERS) || BYTE(OPERATION)) bits|=1;
    if (BYTE(PC_LINK)) bits|=2;
    /* Pending requests of the shared clients. All of them share one lock. */
    for (u32 slot=CLIENTS+0x1cu;slot<CLIENTS+0xa0u;slot+=4) if (WORD(slot)) bits|=4;
    if (WORD(CLIENTS+0x158u) || WORD(PAIRING+0x59cu) || WORD(PAIRING+0x5a8u) ||
        WORD(PAIRING+0x5acu) || WORD(POWER+4u)) bits|=4;
    /* Bluetooth pairing and its links. */
    if (BYTE(PAIRING+0x5dcu) || WORD(PAIRING+0x5e0u) || WORD(PAIRING+0x5e4u) ||
        WORD(PAIRING+0x5e8u) || WORD(PAIRING+0x5ecu) || (!bluetooth && WORD(PAIRING+0x600u))) bits|=8;
    if ((!bluetooth && WORD(POWER+0x2cu)) ||
        BYTE(0xb2bf7b28u) || BYTE(0xb2bf7b3cu) || BYTE(0xb2bf7b50u)) bits|=16;
    if (WORD(0xb2989738u) || WORD(0xb2989740u)) bits|=32;
    if (HALF(0xb188ac60u)&0xf00u || BYTE(0xb188af48u)&0xf8u) bits|=64;
    if (WORD(WIRE+8u) || WORD(WIRE+0x14u) || WORD(WIRE+0x20u)) bits|=128;
    if (WORD(POWER+0x40u)!=0x102054ffu || WORD(POWER+0x44u)!=0x119800c0u) bits|=256;
    if (job.foreign) bits|=512;
    report.busy|=bits;
    return bits;
}

/* Only the latest completion is visible. An event from Bluetooth that this
 * job did not start means that something else is using the controller. */
static void watch(int first)
{
    const u32 event=HALF(COMPLETION),result=WORD(COMPLETION+4u);
    if (HALF(COMPLETION)!=event || WORD(COMPLETION+4u)!=result) return;
    if (!first && !(job.radios&BLUETOOTH) && (event!=job.event || result!=job.result) &&
        (event==0x1000u || event==0x1001u || event==0x1004u || event==0x2000u || event==0x2001u))
        job.foreign=1;
    job.event=event;
    job.result=result;
}

static void wait(u32 ms)
{
    mta_sender_wait(ms);
    watch(0);
}

/* What the power client remembers of its last exchange with the hardware.
 * COLD_START means that it found the power off and then switched it on. */
enum { NEW_ON=4, NEW_OFF=8, SWITCHED_ON=16, BLUETOOTH_ON=64, WAS_OFF=0x400,
       COLD_START=WAS_OFF|SWITCHED_ON|NEW_ON };
static u32 power_flags(void)
{
    const u32 answer=BYTE(WIRE+0x30u);
    return (WORD(0xb2989738u) ? 1u : 0u) | (HALF(0xb188ac60u)&0x100u ? 2u : 0u) |
        (WORD(POWER+0x34u)!=job.on_tick ? NEW_ON : 0u) |
        (WORD(POWER+0x3cu)!=job.off_tick ? NEW_OFF : 0u) |
        (BYTE(WIRE)==1 && BYTE(WIRE+4u)==1 ? SWITCHED_ON : 0u) |
        (WORD(WIRE+8u) ? 32u : 0u) | (BYTE(WIRE+0xcu)==2 && BYTE(WIRE+0x10u)==1 ? BLUETOOTH_ON : 0u) |
        (WORD(WIRE+0x14u) ? 128u : 0u) | (WORD(WIRE+0x20u) ? 256u : 0u) |
        (answer==5 ? 0x200u : answer==6 ? WAS_OFF : 0u);
}

/* C 1.70 keeps two marks for a connected cable, a latch at +4c and the
 * connection at +78, and clears them separately. The others stand for a
 * connection in progress. */
enum { LATCH=1, CONNECTED=2, CONNECTING=4 };
static u32 cable(void)
{
    return (WORD(PTP+0x4cu) ? LATCH : 0u) | (WORD(PTP+0x78u) ? CONNECTED : 0u) |
        (WORD(PTP+0x48u) || WORD(PTP+0x68u) || WORD(PTP+0x6cu) ? CONNECTING : 0u);
}

/* A stop request, power off, or an open PTP session. */
static int interrupted(void)
{
    return mta_sender_stopping() || z72_photo_powering_off() || CALL(0x104797abu,int,u32 *)(0);
}

/* What the camera is doing. A test over USB needs a camera that is ready to
 * take a picture. Other jobs start from playback or a menu. There the capture
 * engine can be ready (2), stopped (4) or in between, in photo and in movie
 * mode, but it must not take a picture (6 to 10) or record. */
enum { INTERRUPTED=1, CABLE=2, ELSEWHERE=4, CAPTURING=8 };
static u32 camera(void)
{
    const u32 engine=BYTE(0xb23f6a80u),record=BYTE(0xb1868b02u);
    const u32 menu=BYTE(0xb1824f0cu),play=BYTE(0xb1828174u),marks=cable();
    u32 bits=interrupted() ? INTERRUPTED : 0u;
    if (job.usb) {
        if (marks!=(LATCH|CONNECTED)) bits|=CABLE;
        if (WORD(0xb25519b8u) || !z72_photo_capture_idle()) bits|=CAPTURING;
    } else {
        if (marks&~job.cable) bits|=CABLE;
        if (!(play>=1 && play<=3) && !(menu>=1 && menu<=3) && BYTE(0xb1821b18u)!=2) bits|=ELSEWHERE;
        if ((engine>=6 && engine<=10) || (record>=1 && record<=5) || WORD(0xb18698e8u) ||
            BYTE(0xb1869364u) || BYTE(0xb1869365u) || BYTE(0xb186936bu)) bits|=CAPTURING;
    }
    report.camera|=bits;
    return bits;
}

static int camera_ready(void) { return !camera() || fail(ERR_CAMERA); }

void airdrop_wlan_reset(void) { report=(__typeof__(report)){0}; }

/* No radio runs except our own, and Wi-Fi has not changed. */
static int undisturbed(void) { return !others() && BYTE(POWER)==job.radios && stamp()==job.epoch; }

/* This takes the time as well. The job's own task has a low priority and may
 * notice a reply much later. */
static void on_reply(u32 event,const u32 *reply)
{
    store(&replied_at,now());
    store(&reply_event,HALF(COMPLETION));
    store(&reply_result,WORD(COMPLETION+4u));
    store(&replied,event==expected && reply && *reply<=1u ? *reply : 2u);
}

/* Never repeat a request. Even one that gets lost can keep the client busy. */
static int call(u32 client,const void *request,u32 event,u32 limit,u32 *elapsed)
{
    expected=event;
    store(&replied,UNKNOWN);
    const u32 start=now();
    report.submit=CALL(client,u32,const void *,void (*)(u32,const u32 *))(request,on_reply);
    if (report.submit!=1) return fail(ERR_SUBMIT);
    while (load(&replied)==UNKNOWN && now()-start<limit) wait(25);
    report.reply=load(&replied);
    *elapsed=(report.reply==UNKNOWN ? now() : load(&replied_at))-start;
    return report.reply==1 || fail(ERR_REPLY);
}

/* The ARM926 publishes each start and stop. A reply alone is not proof:
 * C 1.70 can report success after its own request to that processor failed. */
static u32 observe(u32 previous,u32 wanted)
{
    u32 value=stamp();
    for (u32 i=0;i<20 && (value==previous || (value&255u)!=wanted);++i) {
        if (value!=previous && (value&AIRDROP_RADIO_OTHER)) break;
        wait(10);
        value=stamp();
    }
    return value;
}

static int power_on(void)
{
    static const unsigned char on=0;
    report.stage=POWERING;
    const int accepted=call(POWER_CLIENT,&on,POWER_REPLY,4000,&report.power_ms);
    report.flags=power_flags();
    if (!accepted)
        return report.submit || !undisturbed() || report.flags!=job.flags_before ? lose(ERR_REPLY) : 0;
    /* Someone else had it on already. Leave it as it is. */
    if (report.flags==0x200u && undisturbed()) return fail(ERR_BUSY);
    job.fresh_tick=WORD(POWER+0x34u);
    /* The client asks for the present state first. Without an answer it
     * waits a second and goes on, and the flag still shows the last one. */
    if (report.flags!=COLD_START || report.power_ms>=1000u || !undisturbed() || power_flags()!=COLD_START)
        return lose(ERR_STATE);
    report.stage=POWERED;
    return camera_ready();
}

static int powered_by_us(void)
{
    const u32 variable=NEW_OFF|(job.radios&BLUETOOTH ? BLUETOOTH_ON : 0u);
    return !others() && WORD(POWER+0x34u)==job.fresh_tick && (power_flags()&~variable)==COLD_START;
}

/* Nikon's pairing mode asks for both radios in one request. Two requests give
 * each its own result. The access point image starts without a network and
 * stays silent. The controller counts a radio as started even if that failed. */
static int open_radio(u32 radio,u32 *elapsed)
{
    const u32 request[6]={radio==BLUETOOTH,radio==WIFI,0,0,UNKNOWN,0};
    job.radios|=radio;
    if (call(OPEN_CLIENT,request,OPEN_REPLY,12000,elapsed)) return 1;
    if (report.submit!=1) {
        job.radios&=~radio;
        if (report.submit || !undisturbed()) lose(ERR_SUBMIT);
    } else if (report.reply) lose(ERR_REPLY);
    return 0;
}

static int start_bluetooth(void)
{
    if (!open_radio(BLUETOOTH,&report.bluetooth_ms)) return 0;
    if (!powered_by_us() || !undisturbed()) return fail(ERR_STATE);
    return camera_ready();
}

static int start_wifi(void)
{
    const u32 previous=job.epoch;
    report.stage=STARTING;
    const int accepted=open_radio(WIFI,&report.start_ms);
    if (job.lost) return 0;
    if (!(job.radios&WIFI)) {
        report.stage=POWERED;
        return 0;
    }
    const u32 wanted=AIRDROP_RADIO_STARTED|(accepted ? 1u : 0u);
    job.epoch=observe(previous,wanted);
    report.image=job.area->image;
    report.stage=RUNNING;
    if (job.epoch==previous || (job.epoch&255u)!=wanted || BYTE(POWER)!=job.radios || others())
        return fail(ERR_STATE);
    if (!accepted) return 0;
    if (report.image!=AIRDROP_IMAGE_PATCHED) return fail(ERR_IMAGE);
    return camera_ready();
}

/* Look again at everything that has to be true before the first request. */
static int clear(void)
{
    /* PC connection modes that exclude the camera's own radio. */
    static const unsigned short exclusive[]={0x1902u,0x191cu,0x1279u};
    u32 settings=0;
    for (u32 i=0;i<sizeof(exclusive)/sizeof(*exclusive);++i) settings|=z72_photo_property(exclusive[i])==1;
    job.epoch=stamp();
    job.on_tick=WORD(POWER+0x34u);
    job.off_tick=WORD(POWER+0x3cu);
    job.flags_before=report.flags=power_flags();
    job.cable=cable()&(LATCH|CONNECTED);
    job.foreign=0;
    watch(1);
    if (!undisturbed() || settings || (job.epoch&15u) || (job.flags_before && job.flags_before!=WAS_OFF))
        return fail(ERR_BUSY);
    return camera_ready();
}

int airdrop_wlan_ready(int usb)
{
    enum { LIMIT_MS=5000, POLL_MS=50, QUIET_MS=1000 };
    report=(__typeof__(report)){.stage=CHECKING,.submit=UNKNOWN,.reply=UNKNOWN};
    job=(__typeof__(job)){.usb=usb};
    if (!code_present()) return fail(ERR_CODE);
    job.area=z72_wireless_shared(Z72_AUX_AIRDROP_RADIO_STATE);
    if (!job.area || (u32)job.area&63u) { job.area=0; return fail(ERR_SHARED); }
    const u32 start=now();
    u32 since=start;
    for (;;) {
        const int ok=clear();
        const u32 time=now();
        report.wait_ms=time-start;
        if (!ok) since=time;
        else if (!usb || time-since>=QUIET_MS) break;
        if (mta_sender_stopping() || z72_photo_powering_off() || report.wait_ms>=LIMIT_MS) return fail(ERR_CAMERA);
        mta_sender_wait(POLL_MS);
    }
    report.wait_for=report.busy|(report.camera<<16);
    report.error=report.busy=report.camera=0;
    return 1;
}

int airdrop_wlan_begin(int bluetooth)
{
    if (!clear()) return 0;
    request_image(AIRDROP_IMAGE_REQUEST);
    return power_on() && (!bluetooth || start_bluetooth()) && start_wifi();
}

int airdrop_wlan_owned(void)
{
    watch(0);
    if (report.stage!=RUNNING || !powered_by_us() || BYTE(POWER)!=job.radios || stamp()!=job.epoch)
        return fail(ERR_LOST);
    return !(camera()&(INTERRUPTED|CABLE)) || fail(ERR_CAMERA);
}

static int stop_wifi(void)
{
    static const u32 request[2]={0,1};
    if (!powered_by_us() || BYTE(POWER)!=job.radios || stamp()!=job.epoch ||
        ((job.epoch&255u)!=(AIRDROP_RADIO_STARTED|1u) && (job.epoch&15u))) return lose(ERR_LOST);
    report.stage=STOPPING;
    if (!call(CLOSE_CLIENT,request,CLOSE_REPLY,10000,&report.stop_ms)) return lose(ERR_REPLY);
    const u32 after=observe(job.epoch,AIRDROP_RADIO_STOPPED);
    job.radios&=~WIFI;
    if (others() || BYTE(POWER)!=job.radios || (after&255u)!=AIRDROP_RADIO_STOPPED ||
        load(&reply_event)!=0x7001u || load(&reply_result)) return lose(ERR_STATE);
    job.epoch=after;
    report.stage=STOPPED;
    return 1;
}

static int stop_bluetooth(void)
{
    static const u32 request[2]={1,0};
    if (!(job.radios&BLUETOOTH)) return 1;
    if (!powered_by_us() || !undisturbed()) return lose(ERR_LOST);
    if (!call(CLOSE_CLIENT,request,CLOSE_REPLY,10000,&report.bluetooth_off_ms)) return lose(ERR_REPLY);
    watch(1);
    job.radios=0;
    if (!undisturbed()) return lose(ERR_STATE);
    /* Like Nikon, still cut the power after an error. */
    if (load(&reply_event)!=0x1001u || load(&reply_result)) fail(ERR_STATE);
    return 1;
}

static int power_off(void)
{
    static const unsigned char off=1;
    const u32 flags=power_flags();
    if (!undisturbed() || !code_present() || !powered_by_us()) return lose(ERR_LOST);
    report.stage=UNPOWERING;
    if (!call(POWER_CLIENT,&off,POWER_REPLY,4000,&report.off_ms) || !undisturbed() ||
        WORD(POWER+0x34u)!=job.fresh_tick || power_flags()!=(flags&~SWITCHED_ON) ||
        BYTE(WIRE)!=1u || BYTE(WIRE+4u)) return lose(ERR_STATE);
    report.stage=FINISHED;
    return 1;
}

int airdrop_wlan_end(void)
{
    if (!job.area) return 1;
    int ok=!job.lost;
    if (ok && report.stage==RUNNING) ok=stop_wifi();
    if (ok && (report.stage==POWERED || report.stage==STOPPED)) ok=stop_bluetooth() && power_off();
    request_image(0);
    if (report.image==AIRDROP_IMAGE_LOST) ok=0;
    job.area=0;
    return ok;
}

void airdrop_wlan_log(struct z72_diagnostic_log *log)
{
#define FIELD(name) z72_diagnostics_u32(log,"wlan_" #name,report.name)
    FIELD(stage); FIELD(error); FIELD(wait_ms); FIELD(wait_for); FIELD(busy); FIELD(camera);
    FIELD(flags); FIELD(submit); FIELD(reply); FIELD(image);
    FIELD(power_ms); FIELD(bluetooth_ms); FIELD(start_ms);
    FIELD(stop_ms); FIELD(bluetooth_off_ms); FIELD(off_ms);
#undef FIELD
}
