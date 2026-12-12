/* SPDX-License-Identifier: MIT
 * Independent Z 7II adaptation of tylermcm's MIT original-Z7 screenshot.h.
 * Frozen GUI with one requested live-view frame; no Z7 addresses/layout reused. */
#include "features.h"
#include "extension_settings.h"
#include "f2_menu.h"
#include "display_state.h"
#include "diagnostics.h"
#include "graphics.h"
#include "photo_capture_hooks.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum { FILE_OK=0x043a0080u, FILE_MISSING=0x043a0084u, HEADER=122u,
       CONFIRM_MS=5000u, SAVE_WAIT_MS=5000u, CAPACITY=HEADER+1280u*960u*4u };
enum { IDLE, COPYING, WAIT_CONFIRM, QUEUED, BUSY, DISCARDING };
enum { DISABLED, ARMED, SAVED, NO_SURFACE, NO_MEMORY, NO_NAME, IO_ERROR, TASK_ERROR,
       CAPTURE_BUSY, SNAPSHOT_READY, EXPIRED };
static char drive;
static u32 armed,held=1,af_held=1,job,next_number=1,status,detail,shots,dropped,discarded;
static void *buffer_owner;
static unsigned char *snapshot_file;
static u32 snapshot_started,snapshot_bytes,snapshot_width,snapshot_height,snapshot_output,failed_snapshot;
static u32 snapshot_confirmed,snapshot_canvas,snapshot_kind,late_held=1;
static u32 last_width,last_height,last_output;
static _Alignas(4) unsigned char descriptor[28];
static u32 task[8],supported;
static u32 raw_packets,late_packets,fn_edges,af_edges,raw_fn_time,late_fn_seen;
static u32 snapshot(u32 output);
static int readable(u32 p,u32 size);
static void canvas_complete(u32 id,u32 why);
static void view_cancel(u32 id);
static int notice_blocked(void);
static u32 now(void) { return CALL(0x1062e59du,u32,void)(); }

static u32 capture_guard(void)
{
    return (WORD(0xb25519b8u) ? 1u : 0u) | (WORD(0xb18698e8u) ? 2u : 0u) |
        (BYTE(0xb23f6a80u)!=2 ? 4u : 0u) | (BYTE(0xb23f6a81u) ? 8u : 0u) |
        (z72_photo_capture_owned(0) ? 16u : 0u);
}
static int capture_idle(void) { return !capture_guard(); }
static int ui_screen_active(void)
{
    u32 menu=BYTE(0xb1824f0cu),playback=BYTE(0xb1828174u);
    return (menu>=1 && menu<=3) || (playback>=1 && playback<=3);
}
static u32 snapshot_guard(void)
{
    u32 guard=capture_guard();
    /* Phase 4 is also the non-release-ready menu/playback state observed on
     * C 1.70, not proof of an exposure. Only read-only GUI copying gets this
     * contextual exception. SW2, busy byte, movie and capture owner still gate
     * it, and all storage/encoding retains the original capture_idle check. */
    if (BYTE(0xb23f6a80u)==4 && ui_screen_active()) guard&=~4u;
    return guard;
}
static int snapshot_idle(void) { return !snapshot_guard(); }

static u32 file_status(const char *path)
{
    u32 file[10]={0};
    CALL(0x104d3c01u,void,u32 *,const char *)(file,path);
    u32 result=CALL(0x104d3c05u,u32,u32 *,u32,u32)(file,0,0);
    if (result==FILE_OK && CALL(0x104d3c91u,u32,u32 *)(file)!=FILE_OK) return 0;
    return result;
}

#include "attempts.h"
#include "canvases.h"
#include "notice.h"
#include "viewport.h"

static void load(void)
{
    drive=extension_settings_module_drive();
    char path[]="?:\\EXTENSIONS\\SHOT.ON";
    path[0]=drive;
    armed=(drive=='A' || drive=='B') && file_status(path)==FILE_OK;
    status=armed ? ARMED : DISABLED;
}

/* Canonical physical input from 1038b698, after packet formatting but before
 * remapping/fan-out to GuiMnu/APPLV. Later live callbacks are diagnostic only. */
static void input(u32 packet)
{
    if (!armed || !packet) return;
    __atomic_add_fetch(&raw_packets,1,__ATOMIC_RELAXED);
    u32 fn=z72_f2_held(packet,0)!=0,af=z72_f2_held(packet,2)!=0,time=now();
    u32 pressed=WORD(packet+16);
    u32 fn_down=fn && (!held || (pressed&0x4000u));
    u32 af_down=af && (!af_held || (pressed&0x200000u));
    if (fn_down) {
        raw_fn_time=time;
        __atomic_add_fetch(&fn_edges,1,__ATOMIC_RELEASE);
    }
    if (af_down) ++af_edges;
    if (!fn) failed_snapshot=0;
    if (fn && af_down && failed_snapshot && (u32)(time-snapshot_started)<=CONFIRM_MS) {
        notice_queue(NOTICE_FAILED,failed_snapshot);failed_snapshot=0;
    }
    if (__atomic_load_n(&job,__ATOMIC_ACQUIRE)==WAIT_CONFIRM) {
        if (!fn) discard_wait(ARMED);
        else if ((u32)(time-snapshot_started)>CONFIRM_MS) discard_wait(EXPIRED);
        else if (af_down) {
            u32 expected=WAIT_CONFIRM;
            if (__atomic_compare_exchange_n(&job,&expected,COPYING,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
                current_attempt.confirm_ms=time-snapshot_started;
                current_attempt.guard_confirm=capture_guard();
                /* Confirmation freezes intent, not a storage lease. A brief
                 * menu/AF transition may settle before the worker writes. */
                snapshot_confirmed=time;
                __atomic_store_n(&job,QUEUED,__ATOMIC_RELEASE);
            }
        }
    }
    if (fn_down) {
        struct attempt a=attempt_begin(1,time);
        canvas_observe(&a);
        u32 expected=IDLE;
        if (notice_blocked()) attempt_push(a,ATT_NOTICE);
        else if (af && !af_down) attempt_push(a,ATT_AF_FIRST);
        else if (snapshot_guard()) attempt_push(a,ATT_BUSY);
        else if (a.output!=Z72_LCD_OUTPUT && a.output!=Z72_EVF_OUTPUT) attempt_push(a,ATT_OUTPUT);
        else if (!__atomic_compare_exchange_n(&job,&expected,COPYING,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            ++dropped;attempt_push(a,ATT_BUSY);
        } else {
            current_attempt=a;snapshot_started=time;detail=0;
            status=snapshot(a.output);failed_snapshot=status!=SNAPSHOT_READY ? current_attempt.id : 0;
            if (status==SNAPSHOT_READY && (u32)(now()-snapshot_started)<=CONFIRM_MS) {
                current_attempt.width=snapshot_width;current_attempt.height=snapshot_height;
                current_attempt.canvas=snapshot_canvas;current_attempt.kind=snapshot_kind;
                view_arm(current_attempt.id,snapshot_kind,snapshot_output);
                if (!snapshot_kind && __atomic_load_n(&view_request_id,__ATOMIC_ACQUIRE)) view_at_fn();
                if (af && af_down) {
                    current_attempt.confirm_ms=now()-time;current_attempt.guard_confirm=capture_guard();
                    snapshot_confirmed=now();__atomic_store_n(&job,QUEUED,__ATOMIC_RELEASE);
                } else __atomic_store_n(&job,WAIT_CONFIRM,__ATOMIC_RELEASE);
            } else {
                if (status==SNAPSHOT_READY) { status=EXPIRED;failed_snapshot=0; }
                current_attempt.guard_save=capture_guard();
                attempt_finish(status==EXPIRED ? ATT_EXPIRED : status==NO_MEMORY ? ATT_MEMORY :
                               status==CAPTURE_BUSY ? ATT_BUSY : ATT_SURFACE);
            }
        }
    }
    held=fn;af_held=af;
}
static void late_input(u32 packet)
{
    if (!armed || !packet) return;
    __atomic_add_fetch(&late_packets,1,__ATOMIC_RELAXED);
    u32 fn=z72_f2_held(packet,0)!=0,pressed=WORD(packet+16);
    if (fn && (!late_held || (pressed&0x4000u))) {
        u32 sequence=__atomic_load_n(&fn_edges,__ATOMIC_ACQUIRE),time=now();
        if (sequence!=late_fn_seen && (u32)(time-raw_fn_time)<=CONFIRM_MS) late_fn_seen=sequence;
        else {
            /* Prior unrelated raw events do not prove this Fn1 edge reached
             * the producer. Record missing-edge delivery after boot, too. */
            struct attempt a=attempt_begin(2,time);attempt_push(a,ATT_LATE);
            notice_queue(NOTICE_FAILED,a.id);
        }
    }
    late_held=fn;
}

struct surface { u32 raw,pixels,width,height,index,output,kind; };
static int readable(u32 p,u32 size)
{
    return !(p&1u) && ((p>=0x10020000u && p<=0x12497b78u-size) ||
                      (p>=0xb0000000u && p<=0xc0000000u-size));
}
static int surface_error(u32 reason) { detail=reason;return 0; }
static int surface(struct surface *out,u32 wanted)
{
    u32 output=WORD(Z72_ACTIVE_OUTPUT_BITS)&7u,scene=BYTE(0xb181da91u);
    if (output!=wanted || !((output==Z72_LCD_OUTPUT && scene==0) ||
                           (output==Z72_EVF_OUTPUT && scene==2))) return surface_error(1);
    u32 menu=BYTE(0xb1824f0cu),play=BYTE(0xb1828174u);
    u32 kind=(menu>=1 && menu<=3) ? 1u : (play>=1 && play<=3) ? 2u : 0u;
    u32 width,height,raw,index=0;
    if (kind) {
        /* Original-Z7 selected-layer idea, using the C 1.70 24-byte records
         * established by portrait_display and the native 1056a090/1056a0da.
         * B181D384 is the live canvas, not the menu canvas. */
        u32 table=WORD(Z72_GRAPHICS_TARGET+4);
        if (!registry_readable(table)) return surface_error(2);
        index=CALL(0x1056a0dbu,u32,void)();
        if (index>=33) return surface_error(2);
        u32 record=table+24*index;
        if (BYTE(record+8)!=BYTE(Z72_GRAPHICS_TARGET) || WORD(record+16)) return surface_error(3);
        raw=WORD(record);
        width=*(volatile unsigned short *)(record+10);height=*(volatile unsigned short *)(record+12);
    } else {
        const unsigned short *size=CALL(0x10635147u,const unsigned short *,u32)(0);
        if (!readable((u32)size,4)) return surface_error(4);
        width=size[0];height=size[1];raw=WORD(0xb181d384u);
    }
    if (!((width==720 && height==480) || (output==Z72_EVF_OUTPUT &&
          ((width==1024 && height==768) || (width==1280 && height==960))))) return surface_error(5);
    u32 bytes=width*height*4u,found=0;
    if ((raw&3u) || raw<0xbd200000u || raw>0xd0000000u-bytes ||
        !CALL(0x1056a091u,u32,u32,u32,u32,u32 *)(raw,width|(height<<16),0,&found) ||
        (kind && found!=index)) return surface_error(6);
    if (!kind) index=found; /* Live canvas need not be the last graphics target. */
    u32 pixels=CALL(0x103c5a7bu,u32,u32)(raw);
    if (!pixels || (pixels&3u) || pixels>0xffffffffu-bytes) return surface_error(7);
    *out=(struct surface){raw,pixels,width,height,index,output,kind};
    return 1;
}

static void put16(unsigned char *p,u32 value) { p[0]=value;p[1]=value>>8; }
static void put32(unsigned char *p,u32 value)
{
    for (u32 i=0;i<4;++i) p[i]=value>>(8*i);
}
/* Run 1 established top-down native rows. Negative BMP height preserves them. */
static void bitmap_header(unsigned char *p,u32 width,u32 height)
{
    for (u32 i=0;i<HEADER;++i) p[i]=0;
    u32 bytes=width*height*4;
    p[0]='B';p[1]='M';put32(p+2,HEADER+bytes);put32(p+10,HEADER);
    put32(p+14,108);put32(p+18,width);put32(p+22,0u-height);
    put16(p+26,1);put16(p+28,32);put32(p+30,3);put32(p+34,bytes);
    put32(p+38,2835);put32(p+42,2835);
    put32(p+54,0xff);put32(p+58,0xff00);put32(p+62,0xff0000);put32(p+66,0xff000000u);
    p[70]='B';p[71]='G';p[72]='R';p[73]='s';
}

#include "playback.h"

static int directory(void)
{
    char path[]="?:\\EXTENSIONS\\SHOTS";
    path[0]=drive;
    if (!extension_settings_directory_ready(drive)) return 0;
    return CALL(0x104d3ef1u,u32,const char *)(path) ||
        CALL(0x104d3ea5u,u32,const char *,u32)(path,0x10u)==FILE_OK ||
        CALL(0x104d3ef1u,u32,const char *)(path);
}

static int save(const unsigned char *data,u32 bytes)
{
    if (!capture_idle()) return CAPTURE_BUSY;
    if (!directory()) { detail=1;return IO_ERROR; }
    char path[]="?:\\EXTENSIONS\\SHOTS\\Z72S0000.BMP";
    char temp[]="?:\\EXTENSIONS\\SHOTS\\Z72S0000.TMP";
    enum { DIGITS=sizeof("?:\\EXTENSIONS\\SHOTS\\Z72S")-1 };
    path[0]=temp[0]=drive;
    u32 found=0;
    for (u32 n=next_number;n<=9999;++n) {
        if (!capture_idle()) return CAPTURE_BUSY;
        u32 value=n;
        for (int i=DIGITS+3;i>=DIGITS;--i) { path[i]=temp[i]='0'+value%10;value/=10; }
        u32 state=file_status(path);
        if (state==FILE_OK) continue;
        if (state!=FILE_MISSING) { detail=state;return IO_ERROR; }
        state=file_status(temp);
        if (state==FILE_OK) continue;
        if (state!=FILE_MISSING) { detail=state;return IO_ERROR; }
        next_number=n+1;found=1;break;
    }
    if (!found) return NO_NAME;
    if (!capture_idle()) return CAPTURE_BUSY;
    int file=CALL(0x105beb2bu,int,const char *,u32)(temp,0);
    if (file<0) { detail=(u32)file;return IO_ERROR; }
    u32 offset=0,cancelled=0;
    while (offset<bytes) {
        if (!capture_idle()) { cancelled=1;break; }
        u32 count=bytes-offset,actual=0;
        if (count>65536) count=65536;
        struct { u32 kind; const void *buffer; u32 capacity; } request={1,data+offset,count};
        CALL(0x1034f9edu,void,const void *,u32)(data+offset,count);
        u32 result=CALL(0x105bea79u,u32,int,void *,u32,u32 *)(file,&request,count,&actual);
        if (result || actual!=count) { detail=result ? result : actual;break; }
        offset+=count;
    }
    u32 closed=CALL(0x105be9ddu,u32,int)(file);
    if (closed) detail=closed;
    if (!capture_idle()) cancelled=1;
    if (offset==bytes && !closed && !cancelled && file_status(path)==FILE_MISSING) {
        u32 result=CALL(0x105beb5bu,u32,const char *,const char *)(temp,path);
        if (!result) return SAVED;
        detail=result;
    }
    CALL(0x105beb81u,u32,const char *)(temp);
    return cancelled ? CAPTURE_BUSY : IO_ERROR;
}

static u32 snapshot(u32 output)
{
    if (!snapshot_idle()) return CAPTURE_BUSY;
    if (!snapshot_file) return NO_MEMORY;
    struct surface before,after;
    if (!surface(&before,output)) return NO_SURFACE;
    u32 width=before.kind==0 ? VIEW_W : before.width,height=before.kind==0 ? VIEW_H : before.height;
    u32 bytes=width*height*4u,total=HEADER+bytes;
    if (total>CAPACITY) return NO_SURFACE;
    if (__atomic_load_n(&view_lock,__ATOMIC_ACQUIRE) && bytes>((CAPACITY-VIEW_BYTES)&~63u)-HEADER)
        return CAPTURE_BUSY;
    const volatile u32 *source=(const volatile u32 *)before.pixels;
    u32 copied=0;
    for (u32 y=0;y<height;++y) {
        /* Camera run 5: LCD menu pixels, like info pixels, are top-down.
         * The emulator's menu order was not a camera calibration. Run 6 also confirms LCD playback needs no reversal.
         * EVF GUI order retains unverified legacy handling. */
        u32 bottom_up=before.kind && before.output==Z72_EVF_OUTPUT;
        u32 source_y=height==before.height ? y : view_div(y*before.height,height);
        if (bottom_up) source_y=before.height-1-source_y;
        for (u32 x=0;x<width;++x,copied+=4) {
            if (!(copied&65535u) && !snapshot_idle()) goto copied_pixels;
            u32 rgba=source[source_y*before.width+(width==before.width ? x : view_div(x*before.width,width))];
            put32(snapshot_file+HEADER+copied,rgba);
        }
    }
copied_pixels:;
    /* A mode, output, geometry or surface change cancels before file creation.
     * Stable metadata does not freeze pixels: a concurrent draw can still tear. */
    u32 result=NO_SURFACE;
    if (copied!=bytes || !snapshot_idle()) result=CAPTURE_BUSY;
    else if (surface(&after,output) && before.raw==after.raw && before.pixels==after.pixels &&
        before.width==after.width && before.height==after.height && before.index==after.index && before.kind==after.kind) {
        snapshot_bytes=total;snapshot_width=width;
        snapshot_height=height;snapshot_output=output;
        snapshot_canvas=before.index;snapshot_kind=before.kind;
        result=SNAPSHOT_READY;
    }
    return result;
}

static void step(void)
{
    if (!armed) return;
    notice_watchdog();attempt_log_flush();canvas_log_flush();
    if (__atomic_load_n(&job,__ATOMIC_ACQUIRE)==WAIT_CONFIRM &&
        (u32)(now()-snapshot_started)>CONFIRM_MS) discard_wait(EXPIRED);
    u32 expected=QUEUED;
    if (__atomic_load_n(&job,__ATOMIC_ACQUIRE)==QUEUED && (!capture_idle() || __atomic_load_n(&view_lock,__ATOMIC_ACQUIRE))) {
        current_attempt.guard_save|=capture_guard();
        if ((u32)(now()-snapshot_confirmed)<=SAVE_WAIT_MS) return;
        if (__atomic_compare_exchange_n(&job,&expected,BUSY,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            status=CAPTURE_BUSY;current_attempt.guard_save=capture_guard();current_attempt.bmp=status;
            notice_queue(NOTICE_FAILED,current_attempt.id);attempt_finish(ATT_BUSY_TIMEOUT);attempt_log_flush();
        }
        return;
    }
    if (view_waiting()) return;
    /* A callback may have acquired the tail after the first lock check but
     * before the request expired. Cancelling its request is not completion;
     * wait for its release before reading metadata or reusing the tail. */
    if (__atomic_load_n(&view_lock,__ATOMIC_ACQUIRE)) return;
    expected=QUEUED;
    if (!__atomic_compare_exchange_n(&job,&expected,BUSY,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return;
    detail=0;
    jpeg_status=jpeg_detail=jpeg_id=jpeg_notice_replayed=jpeg_workspace_mode=jpeg_workspace_bytes=0;
    status=CAPTURE_BUSY;current_attempt.guard_save|=capture_guard();
    if (capture_idle() && view_finish()) {
        bitmap_header(snapshot_file,snapshot_width,snapshot_height);
        /* Straight RGBA over black. Never read the GUI again after AF-ON. */
        u32 offset=HEADER;
        for (;offset<snapshot_bytes;offset+=4) {
            if (!((offset-HEADER)&65535u) && !capture_idle()) break;
            unsigned char *p=snapshot_file+offset;
            u32 alpha=p[3];
            for (u32 channel=0;channel<3;++channel) p[channel]=(p[channel]*alpha+127u)/255u;
            p[3]=255;
        }
        if (offset==snapshot_bytes) status=save(snapshot_file,snapshot_bytes);
        if (status==SAVED) {
            last_width=snapshot_width;last_height=snapshot_height;
            last_output=snapshot_output;++shots;
            current_attempt.number=next_number-1;
        }
    }
    /* Preserve the BMP even if encoding, native DCF allocation or JPEG I/O
     * fails. The GUI task publishes feedback only after these frozen pixels
     * and both output attempts are complete. */
    u32 message=status==SAVED ? (save_playback() ? NOTICE_SAVED : NOTICE_PARTIAL) : NOTICE_FAILED;
    current_attempt.jnotice=jpeg_notice_replayed;
    current_attempt.jwork=jpeg_workspace_mode;current_attempt.jbytes=jpeg_workspace_bytes;
    current_attempt.bmp=status;current_attempt.jpeg=jpeg_status;current_attempt.jdetail=jpeg_detail;
    notice_queue(message,current_attempt.id);
    attempt_finish(status==SAVED ? (message==NOTICE_SAVED ? ATT_SAVED : ATT_BMP_ONLY) : ATT_BMP_ERROR);
    attempt_log_flush();
}
static void worker(void *unused)
{
    (void)unused;
    for (;;) { step();CALL(0x103dc539u,void,u32)(100); }
}
static int prepare(void)
{
    const unsigned char *original=CALL(0x103d3dffu,const unsigned char *,u32)(0x10005);
    u32 address=(u32)original;
    if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(descriptor)) ||
        (address>=0xb1800000u && address<=0xb5f00000u-sizeof(descriptor)))) return 1;
    for (u32 i=0;i<sizeof(descriptor);++i) descriptor[i]=original[i];
    descriptor[0]=1;put32(descriptor+8,8192);put16(descriptor+26,0);
    supported=1;
    return 1;
}
static void install(void)
{
    if (!armed) return;
    if (supported) {
        /* One maximum-size reusable buffer, allocated only when armed and
         * resident. It is never freed/reallocated by input or while saving. */
        buffer_owner=CALL(0x1034fe31u,void *,u32,u32)(CAPACITY+127u,0);
        if (!buffer_owner) { armed=0;status=NO_MEMORY;return; }
        snapshot_file=(void *)(((u32)buffer_owner+63u)&~63u);
        CALL(0x103dc46bu,int,void *,void (*)(void *),void *)(task,worker,descriptor);
        if ((int)task[0]>0 && !CALL(0x103606dfu,int,void *)(task)) {
            view_hook=z72_display_frame_observer_install();return;
        }
        CALL(0x1034fe7fu,void,void *)(buffer_owner);
        buffer_owner=0;snapshot_file=0;
    }
    armed=0;status=TASK_ERROR;
}
static void collect(struct z72_diagnostic_log *out)
{
    z72_diagnostics_u32(out,"armed",armed);z72_diagnostics_u32(out,"status",status);
    z72_diagnostics_u32(out,"detail",detail);z72_diagnostics_u32(out,"saved",shots);
    z72_diagnostics_u32(out,"dropped",dropped);z72_diagnostics_u32(out,"width",last_width);
    z72_diagnostics_u32(out,"height",last_height);z72_diagnostics_u32(out,"output",last_output);
    z72_diagnostics_u32(out,"discarded",discarded);z72_diagnostics_u32(out,"job",job);
    z72_diagnostics_u32(out,"jpeg_status",jpeg_status);z72_diagnostics_u32(out,"jpeg_detail",jpeg_detail);
    z72_diagnostics_u32(out,"raw_packets",raw_packets);z72_diagnostics_u32(out,"late_packets",late_packets);
    z72_diagnostics_u32(out,"fn_edges",fn_edges);z72_diagnostics_u32(out,"af_edges",af_edges);
    z72_diagnostics_u32(out,"attempts",attempt_count);z72_diagnostics_u32(out,"log_written",log_written);
    z72_diagnostics_u32(out,"log_errors",log_errors);z72_diagnostics_u32(out,"log_dropped",log_dropped);
    z72_diagnostics_u32(out,"view_calls",view_calls);z72_diagnostics_u32(out,"view_hook",view_hook);
    z72_diagnostics_u32(out,"view_reason",view_latest.reason);
    z72_diagnostics_u32(out,"canvas_dropped",canvas_dropped);
    z72_diagnostics_u32(out,"jpeg_workspace",jpeg_workspace_bytes);
    z72_diagnostics_u32(out,"jpeg_work_mode",jpeg_workspace_mode);
    z72_diagnostics_u32(out,"jpeg_id",jpeg_id);z72_diagnostics_u32(out,"jpeg_saved",jpeg_saved);
}
static const struct z72_diagnostics_source diagnostics={"screenshots",collect};
__attribute__((visibility("hidden"))) const struct z72_feature z72_screenshots={
    .prepare_hooks=prepare,.load_settings=load,.install_hooks=install,.observe_input=late_input,.observe_raw_input=input,.observe_display_frame=view_observe,.diagnostics=&diagnostics,
    .photo_events=&shot_events,.resources=&notice_resources,.after_live=notice_update,.after_live_idle=notice_update
};
