/* SPDX-License-Identifier: MIT */
#include "airdrop_radio.h"
#include "airdrop_shared.h"
#include "awdl_link.h"
#include "bearssl_rand.h"
#include "lwipopts.h"
#include "send_check.h"
#include <string.h>

/* The camera's side of an AWDL link, on the ARM926 inside the sender worker.
 *
 * Receive: monitor mode on the patched CYW43455 image (airdrop_chip_r4.S)
 * delivers only good frames with the AWDL BSSID, each behind Broadcom's
 * 64-byte wl_rxsts with 88 8E at offset 12. C 1.70's data input (0xb10ae430)
 * offers that type to the callback at 0xb1202158 before it looks for a
 * network interface. Nikon sets that slot only while WPS runs.
 * Send: raw frames go into the driver's queue for Ethernet frames, wrapped as
 * EtherType 88 B5, which the patched image takes out again. Nothing comes
 * back, so keep count of the air time and never queue much ahead.
 * An extra ioctl of the patched image reads the radio's random source.
 * Bluetooth: Nikon's stack advertises the message that wakes receivers, and
 * its controller supplies the random numbers for the keys. */
#define WORD(a) (*(volatile u32 *)(a))
#define COMMAND ((u32 (*)(u32,void *,u32,u32,u32,u32,u32))0xb10bf321u)
#define VARIABLE ((u32 (*)(const char *,void *,u32,u32,u32))0xb10bf373u)
#define CHANSPEC ((u32 (*)(unsigned short *,u32,u32))0xb10c041bu)
#define INPUT_SLOT WORD(0xb1202158u)
/* The driver copies a frame into its own queue. Its bus task sends 22 of them
 * at once or whatever is there after 5 ms of silence, unless told to. That
 * timer's callback at 0xb10ae54e shows how. */
#define QUEUE ((int (*)(const void *,u32))0xb10ae38fu)
#define WAKE_BUS ((void (*)(u32))0xb10adc33u)
#define DRIVER 0xb145fea8u
enum { BUS_SEND=0x4d };
/* The calls behind the main processor's own advertising commands. They return
 * 0 when done and 2 while the Bluetooth controller is still working on it. */
#define SET_MESSAGE ((u32 (*)(const unsigned char *,u32))0xb1030445u)
#define SET_SCHEDULE ((u32 (*)(const void *))0xb10304c9u)
#define ADVERTISE ((u32 (*)(void))0xb102fe09u)
#define STOP_ADVERTISING ((u32 (*)(void))0xb102fe37u)
#define ADVERTISING WORD(0xb13674dcu)
enum { GET_CHANNEL=29, GET_MONITOR=107, SET_MONITOR=108, GET_UP=162 };
enum { STATUS_BYTES=64, MAC_HEADER=24, FCS=4, FRAME_MAX=1720, SLOTS=16 };
enum { SPEC_2G=0x1000, SPEC_5G=0xd000, SETTLE_MS=400 };
/* 802.11 access categories. */
enum { FIFO_DATA=1, FIFO_MANAGEMENT=3, SEND_ERRORS=64 };
/* Broadcom's rate words, with the Mb/s and the microseconds for 128 bytes.
 * First 802.11ac MCS 8 on 20 MHz with the short guard interval, then OFDM. */
static const struct rate { u32 word; unsigned char speed,time; } rates[AWDL_RATES]={
    {0x02810018u,86,12},{108,54,19},{48,24,43},{24,12,85},{12,6,171}
};

extern volatile struct airdrop_radio_state airdrop_radio_state;

static struct airdrop_radio_report report;
static const struct airdrop_link *link;
static struct awdl_backend backend;
static br_hmac_drbg_context random_state;
static struct {
    u32 original,channel,level,errors,step,cost,done;
    int listen_only,tuned,high_band,monitor,raised,seeded;
} radio;
/* One producer (the driver's receive task) and one consumer (the worker). */
static struct {
    volatile u32 head,tail,odd,full;
    int held;
    struct { u32 bytes,ms; _Alignas(4) unsigned char data[STATUS_BYTES+FRAME_MAX+FCS]; } slot[SLOTS];
} ring;
/* No longer than an Ethernet frame. */
enum { WRAPPER=24, OUTGOING_MAX=1514-WRAPPER };
static _Alignas(64) struct {
    unsigned char ethernet[16];
    u32 fifo,rate;
    unsigned char frame[AWDL_FRAME_MAX];
} outgoing;
_Static_assert(__builtin_offsetof(__typeof__(outgoing),frame)==WRAPPER,"the layout in airdrop_chip_r4.S");
_Static_assert(AWDL_QOS_HEADER+AWDL_DATA_HEADER+40+20+TCP_MSS<=OUTGOING_MAX,"a full TCP segment");
static _Alignas(64) unsigned char scratch[1536];

static u32 ms(void) { return WORD(0xb1201de0u); }
static u32 micros(void) { return ms()*1000u; }
static void wait(void) { ((void (*)(u32))0xb10a5f68u)(1); }

static u32 get32(const unsigned char *p)
{
    return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
}

/* The idle access point that this job started, with no other user. */
static int owned(void)
{
    return WORD(0xb12007f0u)==1u && !WORD(0xb1200820u) && !WORD(0xb1200844u);
}

static int active(void) { return owned() && airdrop_job_active(); }

static int matches(u32 address,u32 n,u32 expected)
{
    u32 h=2166136261u;
    while (n--) h=(h^*(const volatile unsigned char *)address++)*16777619u;
    return h==expected;
}

/* Exact C 1.70 code for each driver entry and for the input path. */
static int code_present(void)
{
    return matches(0xb10bf320u,82,0xb118e0aeu) && matches(0xb10bf372u,96,0x4f33f535u) &&
        WORD(0xb10c1048u)==0xe00f208eu &&
        matches(0xb10ae430u,72,0x8beeb250u) && WORD(0xb10ae5c0u)==0xb1202158u &&
        matches(0xb10c4630u,6,0xa89f9e4bu) && WORD(0xb10c4674u)==0xb1202150u &&
        matches(0xb10ae38eu,162,0x1ed6a887u) && matches(0xb10adc32u,48,0x99d8d1e3u) &&
        matches(0xb10ae54eu,30,0x6f25d04du) && WORD(0xb10ae5b0u)==DRIVER &&
        *(const volatile unsigned short *)0xb10c041au==0xb51cu &&
        WORD(0xb10c041cu)==0x20000004u && WORD(0xb10c042cu)==0x22049001u &&
        WORD(0xb10bf5ccu)==0x2200b51fu &&
        matches(0xb1030444u,66,0xebf9408du) && matches(0xb10304c8u,58,0xee4ad01cu) &&
        matches(0xb102fe08u,46,0x7b699aa3u) && matches(0xb102fe36u,46,0x76f2a594u) &&
        matches(0xb103e6feu,24,0xb1ecca87u) &&
        *(const volatile unsigned short *)0xb10b4346u==0xb501u && WORD(0xb10b4348u)==0x001a2300u;
}

static int known_version(void)
{
    static const char expected[]="wl0: Jan 17 2022 23:47:33 version 7.45.244 (408afbc CY) FWID 01-c7bff64e";
    memset(scratch,0,256);
    return !VARIABLE("ver",scratch,256,0,0) && !memcmp(scratch,expected,sizeof(expected)-1);
}

static u32 get_word(u32 command)
{
    u32 value=MTA_PENDING;
    return COMMAND(command,&value,4,4,0,0,0) ? MTA_PENDING : value;
}

/* The chanspec, or zero while the radio is elsewhere or scanning. */
static u32 tuned_to(void)
{
    u32 reply[3]={0,0,1};
    unsigned short spec=0;
    if (COMMAND(GET_CHANNEL,reply,sizeof(reply),sizeof(reply),0,0,0) || CHANSPEC(&spec,0,0) ||
        reply[0]!=(spec&255u) || reply[1]!=reply[0] || reply[2]) return 0;
    return spec;
}

/* The RF channel follows an accepted request after a few milliseconds. */
static int set_channel(u32 spec)
{
    unsigned short raw=(unsigned short)spec;
    if (CHANSPEC(&raw,1,0)) return 0;
    const u32 start=ms();
    while (tuned_to()!=spec) {
        if (!owned() || ms()-start>=SETTLE_MS) return 0;
        for (u32 i=0;i<5;++i) wait();
    }
    return 1;
}

static int interface_up(u32 up) { return owned() && !((u32 (*)(u32,u32))0xb10bf5cdu)(up,0); }
static int select_band(u32 band) { return owned() && !((u32 (*)(u32))0xb10b4347u)(band); }
static u32 current_band(void)
{
    u32 band=MTA_PENDING;
    return ((u32 (*)(u32 *))0xb10b4369u)(&band) ? MTA_PENDING : band;
}

/* The camera's region must permit the channel. */
static int permitted(u32 spec)
{
    memset(scratch,0,412);
    scratch[1]=(unsigned char)(spec>>8);
    scratch[6]=100;
    if (VARIABLE("chanspecs",scratch,410,0,0)) return 0;
    const u32 count=get32(scratch);
    for (u32 i=1;i<=count && i<=100u;++i)
        if (get32(scratch+4*i)==spec) return 1;
    return 0;
}

static int restore_channel(void)
{
    if (!radio.tuned) return 1;
    for (u32 tries=0;tries<2 && owned();++tries) {
        if (radio.high_band) {
            /* Bring the interface back up whatever these calls return. */
            if (interface_up(0)) { select_band(0); select_band(2); }
            interface_up(1);
        }
        if (current_band()==2u && set_channel(radio.original)) return 1;
    }
    return 0;
}

/* Apple devices meet on channel 6 and on 44 or 149, depending on the country.
 * Zero picks a 5 GHz one if the camera's region has it, or else channel 6. */
static int tune(u32 channel)
{
    radio.original=tuned_to();
    if (!radio.original || (radio.original&~255u)!=SPEC_2G || current_band()!=2u) return 0;
    radio.tuned=1;
    if (channel!=6u) {
        /* Nikon's own order for a band change. The radio lists the permitted
         * channels of its current band only, so choose after it. */
        radio.high_band=1;
        if (!interface_up(0) || !select_band(0) || !select_band(1) || !interface_up(1)) return 0;
        if (!channel) channel=permitted(SPEC_5G|149u) ? 149u : permitted(SPEC_5G|44u) ? 44u : 6u;
        if (channel==6u) {
            if (!restore_channel()) return 0;
            radio.high_band=0;
        }
    }
    const u32 spec=(channel>14u ? SPEC_5G : SPEC_2G)|channel;
    report.channel=radio.channel=backend.channel=channel;
    return permitted(spec) && set_channel(spec);
}

/* Borrowed from the driver until return. Copy and leave. Zero means OK. */
static u32 monitor_input(const unsigned char *data,u32 bytes)
{
    const u32 head=ring.head,next=(head+1)%SLOTS;
    if (bytes<STATUS_BYTES+MAC_HEADER+FCS || bytes>sizeof(ring.slot[0].data)) {
        ++ring.odd;
        return 0;
    }
    if (next==ring.tail) {
        ++ring.full;
        return 0;
    }
    memcpy(ring.slot[head].data,data,bytes);
    ring.slot[head].bytes=bytes;
    ring.slot[head].ms=ms();
    __asm__ volatile("" ::: "memory");
    ring.head=next;
    return 0;
}

static int receive(struct awdl_rx *rx)
{
    for (;;) {
        if (ring.held) {
            ring.held=0;
            __asm__ volatile("" ::: "memory");
            ring.tail=(ring.tail+1)%SLOTS;
        }
        const u32 tail=ring.tail;
        if (tail==ring.head) return owned() ? 0 : -1;
        ring.held=1;
        const unsigned char *status=ring.slot[tail].data,*frame=status+STATUS_BYTES;
        const u32 bytes=ring.slot[tail].bytes-STATUS_BYTES-FCS,signal=get32(status+30);
        if (!report.frames++ || (int)signal>(int)report.signal) report.signal=signal;
        /* The MAC already dropped damaged frames. This confirms the length.
         * Ethernet and our photos use the same CRC. */
        if (mta_photo_crc(frame,bytes)!=get32(frame+bytes)) { ++report.bad; continue; }
        if (frame[0]!=0xd0) ++report.data;
        else if (bytes>MAC_HEADER+6 && frame[MAC_HEADER+6]==AWDL_MIF) ++report.mif;
        else ++report.psf;
        *rx=(struct awdl_rx){frame,bytes,radio.channel,ring.slot[tail].ms*1000u};
        return 1;
    }
}

/* Microseconds until the radio has sent everything, if all goes well. */
static u32 backlog(void)
{
    const u32 left=radio.done-micros();
    return left<0x80000000u ? left : 0;
}

static int sending(void) { return backlog()!=0; }

/* 802.11ac is for 5 GHz only. */
static const struct rate *rate_at(u32 step)
{
    return rates+(!step && radio.channel==6u ? 1u : step);
}

static void set_rate(u32 step)
{
    report.slower+=step>radio.step;
    radio.step=step;
    report.rate=rate_at(step)->speed;
}

static unsigned char *reserve(u32 bytes,int unicast,u32 deadline)
{
    /* Contention, preamble, FCS and the receiver's answer. */
    enum { OVERHEAD_US=200, EXTRA_BYTES=64, AHEAD_US=10000 };
    const struct rate *rate=rate_at(unicast ? radio.step : AWDL_RATES-1);
    const u32 waiting=unicast ? backlog() : 0,cost=OVERHEAD_US+((bytes+EXTRA_BYTES)*rate->time>>7);
    if (radio.listen_only || bytes>OUTGOING_MAX || waiting>AHEAD_US ||
        (int)(deadline-micros()-waiting-cost)<0) return 0;
    radio.cost=cost;
    outgoing.ethernet[12]=0x88;
    outgoing.ethernet[13]=0xb5;
    outgoing.fifo=unicast ? FIFO_DATA : FIFO_MANAGEMENT;
    outgoing.rate=rate->word;
    return outgoing.frame;
}

static int send(u32 bytes)
{
    if (!owned()) return -1;
    const u32 start=ms();
    const int status=QUEUE(&outgoing,WRAPPER+bytes);
    const u32 elapsed=ms()-start;
    if (elapsed>report.send_max_ms) report.send_max_ms=elapsed;
    if (status) {
        /* A lack of buffers clears up by itself. */
        report.last_error=(u32)status;
        ++report.busy;
        return ++radio.errors<SEND_ERRORS ? 0 : -1;
    }
    *(volatile unsigned char *)(WORD(DRIVER)+BUS_SEND)=1;
    WAKE_BUS(DRIVER);
    radio.errors=0;
    radio.done=micros()+backlog()+radio.cost;
    ++report.sent;
    report.sent_data+=(outgoing.frame[0]&12u)==8u;
    return 1;
}

/* Candidate offsets from Android bcmdhd's wl_cnt_t, shifted to the 848-byte
 * version 10 reply of this firmware. Differences only. */
#define COUNTERS(X) X(tx_all,196) X(tx_ctl,20) X(tx_data,4) X(tx_retry,12) X(tx_error,16) \
    X(tx_ack,208) X(rx_ack,308) X(rx_data,288) X(rx_crc,468)
static void count(int end)
{
    memset(scratch,0,sizeof(scratch));
    if (VARIABLE("counters",scratch,sizeof(scratch),0,0) || get32(scratch)!=(10u|(848u<<16))) return;
#define X(name,offset) report.name=get32(scratch+offset)-(end ? report.name : 0);
    COUNTERS(X)
#undef X
}

/* Encryption keys need numbers that nobody can guess. They come from the
 * Bluetooth controller, eight bytes at a time, as in an Android transfer.
 * The Wi-Fi part has a source of its own, behind its WPA2 nonces, but on the
 * camera each value depended too much on the one before. That source and the
 * counters are only mixed in. Listening needs no keys and has no Bluetooth. */
static int seed_random(void)
{
    enum { WIFI_BYTES=1024, KEY_BYTES=48, DRAW_BYTES=8 };
    memset(scratch,0,sizeof(scratch));
    if (COMMAND(AIRDROP_RANDOM,scratch,WIFI_BYTES,WIFI_BYTES,0,0,0)) return 0;
    for (u32 i=0;i<WIFI_BYTES;++i)
        for (u32 bits=scratch[i];bits;bits&=bits-1) ++report.random;
    br_hmac_drbg_init(&random_state,&br_sha256_vtable,scratch,WIFI_BYTES);
    VARIABLE("counters",scratch,sizeof(scratch),0,0);
    br_hmac_drbg_update(&random_state,scratch,sizeof(scratch));
    int ready=radio.listen_only;
    if (!ready && airdrop_job_random(scratch,KEY_BYTES)) {
        ready=1;
        /* Reject a source that is stuck. */
        for (u32 i=DRAW_BYTES;i<KEY_BYTES;i+=DRAW_BYTES)
            ready&=memcmp(scratch+i-DRAW_BYTES,scratch+i,DRAW_BYTES)!=0;
        br_hmac_drbg_update(&random_state,scratch,KEY_BYTES);
    }
    mta_wipe(scratch,sizeof(scratch));
    return ready;
}

int airdrop_radio_random(unsigned char *out,u32 bytes)
{
    if (!radio.seeded) return 0;
    br_hmac_drbg_generate(&random_state,out,bytes);
    return 1;
}

static u32 promiscuous(void)
{
    u32 level=MTA_PENDING;
    return VARIABLE("monitor_promisc_level",&level,4,0,0) ? MTA_PENDING : level;
}

static int set_promiscuous(u32 level) { return !VARIABLE("monitor_promisc_level",&level,4,1,0); }
static u32 set_monitor(u32 on) { return COMMAND(SET_MONITOR,&on,4,4,1,0,0); }

/* A Mac offers its AirDrop service only while it hears this message. Nobody
 * can connect to the camera through it. For such a message the interval, in
 * units of 0.625 ms, must be 100 ms or more. It grows after 30 s, and another
 * 60 s later the stack stops by itself. */
static void wake_receivers(const unsigned char *message,u32 bytes)
{
    enum { NOT_CONNECTABLE=3, GENERAL_DISCOVERY=2, ALL_CHANNELS=7 };
    static const struct {
        unsigned char type,discovery,filter,channels;
        unsigned short fast[2];
        u32 fast_ms;
        unsigned short slow[2];
        u32 slow_ms;
        unsigned char peer[8];
    } schedule={NOT_CONNECTABLE,GENERAL_DISCOVERY,0,ALL_CHANNELS,{160,240},30000,{1600,4000},60000,{0}};
    _Static_assert(sizeof(schedule)==28,"Nikon's advertising parameters");
    if (radio.listen_only) return;
    report.wake=SET_MESSAGE(message,bytes);
    if (!report.wake) report.wake=SET_SCHEDULE(&schedule);
    if (!report.wake) report.wake=ADVERTISE();
}

static int start(const unsigned char *wake,u32 bytes)
{
    report.stage=2;
    report.error=AIRDROP_RADIO_BUSY;
    if (!active() || INPUT_SLOT || get_word(GET_UP)!=1u || get_word(GET_MONITOR)) return 0;
    wake_receivers(wake,bytes);
    report.error=AIRDROP_RADIO_TUNE;
    if (!tune(radio.channel)) return 0;
    report.stage=3;
    report.error=AIRDROP_RADIO_MONITOR;
    /* Level 1 makes the MAC accept other networks' frames. Read the original
     * before monitor mode is on. Reading it afterwards failed on the camera. */
    radio.level=promiscuous();
    report.last_error=radio.level;
    if (radio.level) return 0;
    memset(&ring,0,sizeof(ring));
    __asm__ volatile("" ::: "memory");
    INPUT_SLOT=(u32)monitor_input;
    radio.monitor=1;
    report.last_error=set_monitor(1);
    if (get_word(GET_MONITOR)!=1u) return 0;
    radio.raised=1;
    if (!set_promiscuous(1) || promiscuous()!=1u || !active()) return 0;
    count(0);
    radio.done=micros();
    if (ADVERTISING) report.wake=1;
    report.stage=4;
    report.error=0;
    report.ms=ms();
    return 1;
}

/* Undo every change, also after a partial start. */
static int stop(void)
{
    int ok=1;
    if (report.stage==4) {
        report.ms=ms()-report.ms;
        report.schedules=link->session->actions;
        report.packets=link->session->packets;
        for (u32 i=0;i<AWDL_NEIGHBORS;++i) report.peers+=!!link->session->peers[i].valid;
        count(1);
    }
    if (radio.raised) {
        set_promiscuous(radio.level);
        ok&=promiscuous()==radio.level;
    }
    if (radio.monitor) {
        for (u32 tries=0;tries<3 && get_word(GET_MONITOR);++tries) set_monitor(0);
        ok&=get_word(GET_MONITOR)==0;
        /* Give up the slot only if it is still ours. */
        if (INPUT_SLOT==(u32)monitor_input) INPUT_SLOT=0;
        else ok=0;
        for (u32 i=0;i<5;++i) wait();
    }
    ok&=restore_channel();
    /* The main processor switches Bluetooth off after this job. */
    if (report.wake) STOP_ADVERTISING();
    report.odd=ring.odd;
    report.full=ring.full;
    report.restored=(u32)ok;
    if (!ok) report.error=AIRDROP_RADIO_RESTORE;
    radio.seeded=0;
    mta_wipe(&random_state,sizeof(random_state));
    return ok;
}

const struct airdrop_link *airdrop_radio_open(u32 channel,int listen_only)
{
    memset(&report,0,sizeof(report));
    memset(&radio,0,sizeof(radio));
    report.stage=1;
    radio.listen_only=listen_only;
    report.image=airdrop_radio_state.image;
    report.error=AIRDROP_RADIO_IMAGE;
    if (report.image!=AIRDROP_IMAGE_PATCHED || !active()) return 0;
    report.error=AIRDROP_RADIO_CODE;
    if (!code_present()) return 0;
    report.error=AIRDROP_RADIO_VERSION;
    if (!known_version()) return 0;
    radio.channel=channel;
    /* The MAC acknowledges frames for this address only. */
    report.error=AIRDROP_RADIO_ADDRESS;
    backend=(struct awdl_backend){
        .channel=channel ? channel : 6u,.ms=ms,.micros=micros,.active=active,.owned=owned,.start=start,.stop=stop,
        .receive=receive,.reserve=reserve,.send=send,.sending=sending,.rate=set_rate,.wait=wait,
        .entropy=airdrop_radio_random
    };
    if (VARIABLE("cur_etheraddr",backend.address,sizeof(backend.address),0,0)) return 0;
    report.error=AIRDROP_RADIO_RANDOM;
    if (!(radio.seeded=seed_random())) return 0;
    link=awdl_link_open(&backend);
    if (link) report.error=0;
    return link;
}

void airdrop_radio_details(struct airdrop_radio_report *out) { *out=report; }
