/* SPDX-License-Identifier: MIT */
/* Bounded input/worker metadata queue; all text formatting and file I/O are
 * worker-only. Append API follows sdk/core/nef_file.c, never a guessed mode. */
enum { ATT_SAVED, ATT_BMP_ONLY, ATT_RELEASED, ATT_EXPIRED, ATT_BUSY, ATT_NOTICE,
       ATT_AF_FIRST, ATT_SURFACE, ATT_BUSY_TIMEOUT, ATT_BMP_ERROR, ATT_LATE,
       ATT_MEMORY, ATT_OUTPUT, ATT_POPUP_SHOW, ATT_POPUP_HIDE, ATT_POPUP_LOST,
       ATT_POPUP_REFUSED, ATT_POPUP_EXPIRED, ATT_POPUP_CANCEL, ATT_QUEUE=64, LOG_LIMIT=65536 };
struct attempt {
    u32 id,start,confirm_ms,total_ms,source,menu,playback,output,guard_fn,guard_confirm,guard_save;
    u32 phase,width,height,canvas,kind,bmp,number,jpeg,jdetail,why,raw,late,detail,jnotice,popup,plabel,pdetail,jwork,jbytes,vp,vwhy,vrows,vframe,vfmt,vw,vh,vpitch,vage,vtype,vy,vuv,vl,vt,vdx,vdy,vdw,vdh,vms,vcalls,vguard,vstop,vretry;
};
static struct attempt current_attempt;
static struct { u32 ready;struct attempt record; } attempt_queue[ATT_QUEUE];
static u32 attempt_head,attempt_tail,attempt_count,log_dropped,log_errors,log_written;
static u32 log_next=1,log_size,log_retry,log_backoff;
static char log_path[48];
static int directory(void);

static struct attempt attempt_begin(u32 source,u32 time)
{
    struct attempt a={0};
    a.id=__atomic_add_fetch(&attempt_count,1,__ATOMIC_RELAXED);a.start=time;a.source=source;
    a.menu=BYTE(0xb1824f0cu);a.playback=BYTE(0xb1828174u);
    a.output=WORD(Z72_ACTIVE_OUTPUT_BITS)&7u;a.phase=BYTE(0xb23f6a80u);a.guard_fn=capture_guard();
    a.raw=__atomic_load_n(&raw_packets,__ATOMIC_RELAXED);
    a.late=__atomic_load_n(&late_packets,__ATOMIC_RELAXED);
    return a;
}
static void attempt_push(struct attempt a,u32 why)
{
    a.total_ms=now()-a.start;a.why=why;
    if (a.source==1) { view_cancel(a.id);canvas_complete(a.id,why); }
    for (u32 retry=0;retry<4;++retry) {
        u32 head=__atomic_load_n(&attempt_head,__ATOMIC_RELAXED);
        u32 tail=__atomic_load_n(&attempt_tail,__ATOMIC_ACQUIRE);
        if (head-tail>=ATT_QUEUE) break;
        u32 expected=head;
        if (__atomic_compare_exchange_n(&attempt_head,&expected,head+1,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) {
            u32 slot=head&(ATT_QUEUE-1);
            attempt_queue[slot].record=a;
            __atomic_store_n(&attempt_queue[slot].ready,1,__ATOMIC_RELEASE);return;
        }
    }
    __atomic_add_fetch(&log_dropped,1,__ATOMIC_RELAXED);
}
static void attempt_finish(u32 why)
{
    current_attempt.detail=detail;
    attempt_push(current_attempt,why);
    __atomic_store_n(&job,IDLE,__ATOMIC_RELEASE);
}
static void discard_wait(u32 reason)
{
    u32 expected=WAIT_CONFIRM;
    if (__atomic_compare_exchange_n(&job,&expected,DISCARDING,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        status=reason;++discarded;
        attempt_finish(reason==EXPIRED ? ATT_EXPIRED : ATT_RELEASED);
    }
}

static _Alignas(64) unsigned char attempt_line[12288];
static u32 line_size;
static void line_text(const char *text)
{ while (*text && line_size<sizeof(attempt_line)-2) attempt_line[line_size++]=(unsigned char)*text++; }
static void line_number(const char *key,u32 value)
{
    char digits[10];u32 count=0;
    line_text(key);
    do { digits[count++]=(char)('0'+value%10);value/=10; } while (value);
    while (count && line_size<sizeof(attempt_line)-2) attempt_line[line_size++]=(unsigned char)digits[--count];
}
static void attempt_format(const struct attempt *a)
{
    static const char *const outcomes[]={"saved","bmp_only","fn_released","confirm_timeout","busy",
        "notice_busy","af_first","surface_refused","busy_timeout","bmp_error","late_only","no_memory","output_refused",
        "popup_shown","popup_hidden","popup_lost","popup_refused","popup_expired","popup_cancelled"};
    line_size=0;
    line_number("id=",a->id);line_text(a->source==1 ? " src=raw result=" : a->source==3 ? " src=gui result=" : " src=late result=");
    line_text(outcomes[a->why]);
    line_number(" t=",a->start);line_number(" confirm_ms=",a->confirm_ms);line_number(" total_ms=",a->total_ms);
    line_number(" menu=",a->menu);line_number(" pb=",a->playback);line_number(" output=",a->output);
    line_number(" guard_fn=",a->guard_fn);line_number(" guard_af=",a->guard_confirm);
    line_number(" guard_save=",a->guard_save);line_number(" phase=",a->phase);
    line_number(" canvas=",a->canvas);line_number(" kind=",a->kind);
    line_number(" w=",a->width);line_number(" h=",a->height);
    line_number(" bmp=",a->bmp);line_number(" number=",a->number);
    line_number(" jpeg=",a->jpeg);line_number(" jdetail=",a->jdetail);line_number(" detail=",a->detail);
    line_number(" vguard=",a->vguard);line_number(" vstop=",a->vstop);line_number(" vretry=",a->vretry);
    line_number(" vp=",a->vp);line_number(" vwhy=",a->vwhy);line_number(" vframe=",a->vframe);line_number(" vfmt=",a->vfmt);
    line_number(" vw=",a->vw);line_number(" vh=",a->vh);line_number(" vpitch=",a->vpitch);line_number(" vage=",a->vage);
    line_number(" vtype=",a->vtype);line_number(" vy=",a->vy);line_number(" vuv=",a->vuv);
    line_number(" vl=",a->vl);line_number(" vt=",a->vt);line_number(" vdx=",a->vdx);line_number(" vdy=",a->vdy);
    line_number(" vdw=",a->vdw);line_number(" vdh=",a->vdh);line_number(" vrows=",a->vrows);line_number(" vms=",a->vms);line_number(" vcalls=",a->vcalls);
    line_number(" jwork=",a->jwork);line_number(" jbytes=",a->jbytes);
    line_number(" jnotice=",a->jnotice);line_number(" popup=",a->popup);
    line_number(" plabel=",a->plabel);line_number(" pdetail=",a->pdetail);
    line_number(" raw=",a->raw);line_number(" late=",a->late);line_text("\r\n");
}
static int attempt_log_open(void)
{
    if (log_path[0]) return 1;
    if (!directory()) return 0;
    const char pattern[]="?:\\EXTENSIONS\\SHOTS\\SHOT0000.LOG";
    for (u32 n=log_next;n<=9999;++n) {
        for (u32 i=0;i<sizeof(pattern);++i) log_path[i]=pattern[i];
        log_path[0]=drive;u32 value=n;
        enum { DIGITS=sizeof("?:\\EXTENSIONS\\SHOTS\\SHOT")-1 };
        for (int i=DIGITS+3;i>=DIGITS;--i) { log_path[i]=(char)('0'+value%10);value/=10; }
        u32 state=file_status(log_path);
        if (state==FILE_OK) continue;
        if (state!=FILE_MISSING) break;
        log_next=n+1;
        int file=CALL(0x105beb2bu,int,const char *,u32)(log_path,0);
        if (file<0) break;
        if (CALL(0x105be9ddu,u32,int)(file)) break;
        log_size=0;return 1;
    }
    log_path[0]=0;return 0;
}
static int attempt_log_append(void)
{
    if (log_size+line_size>LOG_LIMIT) log_path[0]=0;
    if (!attempt_log_open()) return 0;
    u32 file[10]={0},position=~0u,actual=0;
    CALL(0x104d3c01u,void,u32 *,const char *)(file,log_path);
    /* Existing read/write, no truncation, as nx_open/nx_seek/nx_write. */
    if (CALL(0x104d3c05u,u32,u32 *,u32,u32)(file,2,0x20)!=FILE_OK) return 0;
    int ok=file[7]==0 && file[6]==log_size &&
        CALL(0x104d3d91u,int,u32 *,u32,u32,u32 *)(file,log_size,0,&position) && position==log_size;
    if (ok) {
        struct { u32 kind;void *buffer;u32 capacity; } request={1,attempt_line,sizeof(attempt_line)};
        CALL(0x1034f9edu,void,const void *,u32)(attempt_line,sizeof(attempt_line));
        ok=CALL(0x104d3d43u,u32,u32 *,const void *,u32,u32 *)(file,&request,line_size,&actual)==FILE_OK && actual==line_size;
    }
    if (CALL(0x104d3c91u,u32,u32 *)(file)!=FILE_OK) ok=0;
    if (ok) log_size+=line_size;
    return ok;
}
static void attempt_log_flush(void)
{
    if (!armed || !capture_idle() || (log_backoff && (u32)(now()-log_retry)<1000)) return;
    for (u32 n=0;n<4;++n) {
        u32 tail=__atomic_load_n(&attempt_tail,__ATOMIC_RELAXED);
        if (tail==__atomic_load_n(&attempt_head,__ATOMIC_ACQUIRE)) return;
        u32 slot=tail&(ATT_QUEUE-1);
        if (!__atomic_load_n(&attempt_queue[slot].ready,__ATOMIC_ACQUIRE) || !capture_idle()) return;
        attempt_format(&attempt_queue[slot].record);
        if (!attempt_log_append()) {
            ++log_errors;log_path[0]=0;log_retry=now();log_backoff=1;return;
        }
        log_backoff=0;++log_written;
        __atomic_store_n(&attempt_queue[slot].ready,0,__ATOMIC_RELEASE);
        __atomic_store_n(&attempt_tail,tail+1,__ATOMIC_RELEASE);
    }
}
