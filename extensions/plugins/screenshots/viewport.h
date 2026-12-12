/* SPDX-License-Identifier: MIT */
/* Native frame descriptor/ranges follow histogram_horizon/waveform.c.
 * The shared checked hook runs before release of the borrowed display frame.
 * Cache only a scaled RGB plane in the existing snapshot allocation's tail.
 * JPEG may reuse that tail only after the frozen frame has consumed it. */
enum { VIEW_W=720, VIEW_H=480, VIEW_BYTES=VIEW_W*VIEW_H*4u, VIEW_WAIT=300, VIEW_FN_WAIT=1600, VIEW_PAGE_TABLE=0xb2b74000u };
enum { VP_NONE, VP_READY, VP_BAD_DESCRIPTOR, VP_FORMAT, VP_GEOMETRY, VP_MAPPING,
       VP_CHANGED, VP_STALE, VP_CONTEXT, VP_LOCKED, VP_HOOK, VP_PENDING };
struct shot_view {
    u32 id,reason,guard,stop,retries,token,release,frame,y,uv,pitch,rows,width,height,left,top,dx,dy,dw,dh,type,format,output,kind,tick,cost;
};
static struct shot_view view_latest;
static u32 view_lock,view_valid,view_hook,view_calls;
static u32 view_request_id,view_request_tick,view_request_output,view_retries;
static unsigned short view_columns[VIEW_W];
static unsigned char *view_pixels(void)
{ return snapshot_file+((CAPACITY-VIEW_BYTES)&~63u); }
static int view_span(u32 address,u32 bytes)
{
    if (!bytes || address<0x40000000u || address>0xffffffffu-bytes) return 0;
    for (u32 n=address>>20;n<=(address+bytes-1u)>>20;++n) {
        u32 entry=WORD(VIEW_PAGE_TABLE+4*n)^(n<<20);
        if (entry!=0x14422u && entry!=0x14426u) return 0;
    }
    return 1;
}
static unsigned char view_clip(int value)
{ return value<0 ? 0 : value>255 ? 255 : (unsigned char)value; }
static u32 view_div(u32 n,u32 d)
{
    u32 q=0;
    for (u32 bit=1u<<16;bit;bit>>=1) if ((q|bit)*d<=n) q|=bit;
    return q;
}
static int view_descriptor(struct shot_view *v,u32 route,u32 frame)
{
    u32 root=route==0 ? 0xb1d697dcu : 0xb1d6ad3cu;
    v->frame=frame;v->reason=VP_BAD_DESCRIPTOR;
    if (frame<root+0xf8 || frame>=root+0x538 || (frame-root-0xf8)%0x88u) return 0;
    v->token=WORD(frame+0x6c);v->release=WORD(frame+0x84);
    v->type=WORD(frame);v->format=*(volatile unsigned short *)(frame+4);
    v->pitch=*(volatile unsigned short *)(frame+6);
    v->rows=*(volatile unsigned short *)(frame+0xc);
    v->width=*(volatile unsigned short *)(frame+0xe);v->height=*(volatile unsigned short *)(frame+0x10);
    v->left=*(volatile unsigned short *)(frame+0x12);v->top=*(volatile unsigned short *)(frame+0x14);
    /* 103e1d30..42 chooses cropped vs uncropped Y/UV by descriptor type. */
    v->y=WORD(frame+(v->type ? 0x18 : 0x20));v->uv=WORD(frame+(v->type ? 0x1c : 0x24));
    v->dx=*(volatile unsigned short *)(frame+0x70);v->dy=*(volatile unsigned short *)(frame+0x72);
    /* Native 103fadbc translates both corners of this rectangle. */
    u32 right=*(volatile unsigned short *)(frame+0x74),bottom=*(volatile unsigned short *)(frame+0x76);
    v->dw=right>v->dx ? right-v->dx : 0;v->dh=bottom>v->dy ? bottom-v->dy : 0;
    if (!v->type) {
        /* Native 103e1da0 uses full dimensions for the uncropped source. */
        v->width=*(volatile unsigned short *)(frame+0xa);v->height=v->rows;
        v->left=v->top=0;
    }
    v->reason=VP_FORMAT;
    /* Native format 2 is the semiplanar 8-bit Y/UV path also used by the
     * repository's HD/UHD movie descriptors (Y stride*rows + half-size UV).
     * Do not guess packed/10-bit/RGB formats or dereference them. */
    if (v->type>1 || v->format!=2) return 0;
    v->reason=VP_GEOMETRY;
    if (!v->width || !v->height || !v->pitch || v->pitch>4096 || (v->pitch&1u) ||
        !v->rows || v->rows>4096 || (v->rows&1u) ||
        v->left+v->width>v->pitch || v->top+v->height>v->rows ||
        !v->dw || !v->dh || v->dx+v->dw>8192 || v->dy+v->dh>8192) return 0;
    v->reason=VP_MAPPING;
    if (v->uv<=v->y || v->uv-v->y<v->pitch*v->rows ||
        !view_span(v->y,v->pitch*v->rows) || !view_span(v->uv,v->pitch*(v->rows/2))) return 0;
    return 1;
}
/* Read-only viewport guards differ from storage admission. AF may make the
 * release-ready phase/busy predicates false; do not mistake that for exposure.
 * Full release, native shot flags, movie mode and extension ownership still
 * abort. Never relax the original capture_guard used for storage/encoding. */
static int view_context(struct shot_view *v,u32 request)
{
    u32 guard=capture_guard(),phase=BYTE(0xb23f6a80u);
    u32 af=WORD(0xb23f7edcu) || WORD(0xb18698f4u);
    v->guard|=guard;v->stop=0;
    if ((guard&(1u|2u|16u)) || ((guard&8u) && !af) ||
        (phase!=2 && !(phase==4 && af))) v->stop|=2u;
    /* Native exposure/release state flags, as in photo_capture_state.h. */
    if (BYTE(0xb1869364u) || BYTE(0xb1869365u) || BYTE(0xb186936bu) ||
        WORD(0xb18693a8u) || WORD(0xb18693acu)) { v->guard|=32u;v->stop|=2u; }
    if (ui_screen_active()) v->stop|=1u;
    if ((WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)!=v->output) v->stop|=8u;
    if (request!=__atomic_load_n(&view_request_id,__ATOMIC_ACQUIRE)) v->stop|=4u;
    return !v->stop;
}
static int view_same(const struct shot_view *v,const struct shot_view *a)
{
    return v->frame==a->frame && v->y==a->y && v->uv==a->uv && v->type==a->type &&
        v->format==a->format && v->width==a->width && v->height==a->height &&
        v->pitch==a->pitch && v->rows==a->rows && v->left==a->left && v->top==a->top &&
        v->dx==a->dx && v->dy==a->dy && v->dw==a->dw && v->dh==a->dh &&
        v->token==a->token && v->release==a->release;
}
static void view_observe(u32 route,u32 frame)
{
    if (!armed || !snapshot_file || (route!=0 && route!=2)) return;
    ++view_calls;
    u32 request=__atomic_load_n(&view_request_id,__ATOMIC_ACQUIRE);
    if (!request) return; /* No conversions, descriptor reads or clocks while idle. */
    u32 state=__atomic_load_n(&job,__ATOMIC_ACQUIRE);
    if (state!=COPYING && state!=WAIT_CONFIRM && state!=QUEUED) return;
    u32 time=now(),output=route==0 ? Z72_LCD_OUTPUT : Z72_EVF_OUTPUT;
    if (output!=view_request_output || (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)!=output) return;
    if (__atomic_exchange_n(&view_lock,1,__ATOMIC_ACQUIRE)) return;
    if (request!=__atomic_load_n(&view_request_id,__ATOMIC_ACQUIRE)) goto unlock;
    struct shot_view v={.id=request,.output=output,.tick=time,.kind=0,.retries=view_retries};
    u32 previous_cost=view_latest.id==request ? view_latest.cost : 0;
    if (view_latest.id==request) v.guard=view_latest.guard;
    if ((u32)(time-view_request_tick)>VIEW_WAIT) { v.reason=VP_STALE;goto complete; }
    __atomic_store_n(&view_valid,0,__ATOMIC_RELEASE);
    if (!view_context(&v,request)) { v.reason=VP_CONTEXT;goto complete; }
    if (!view_descriptor(&v,route,frame)) goto complete;
    /* This rectangle is in source/display-frame coordinates, not GUI pixels.
     * Run7's 1024x682 frame therefore fills 720x480, with ~0.1% aspect change.
     * Do not reject it merely because it is larger than the GUI surface. */
    u32 screen_w=v.dx+v.dw,screen_h=v.dy+v.dh;
    for (u32 x=0;x<VIEW_W;++x) {
        u32 px=view_div(x*screen_w,VIEW_W);
        view_columns[x]=(px<v.dx || px>=v.dx+v.dw) ? 0xffffu :
            v.left+view_div((px-v.dx)*v.width,v.dw);
    }
    unsigned char *cache=view_pixels();
    for (u32 y=0;y<VIEW_H;++y) {
        if (!(y&31u) && !view_context(&v,request)) {
            v.reason=VP_CONTEXT;goto complete;
        }
        u32 py=view_div(y*screen_h,VIEW_H);
        u32 sy=(py<v.dy || py>=v.dy+v.dh) ? 0xffffu : v.top+view_div((py-v.dy)*v.height,v.dh);
        for (u32 x=0;x<VIEW_W;++x) {
            unsigned char *p=cache+4*(y*VIEW_W+x);
            p[0]=p[1]=p[2]=0;p[3]=255;
            if (sy==0xffffu || view_columns[x]==0xffffu) continue;
            u32 sx=view_columns[x];
            int Y=BYTE(v.y+sy*v.pitch+sx)-16;
            u32 chroma=v.uv+(sy/2)*v.pitch+(sx&~1u);
            int U=BYTE(chroma)-128,V=BYTE(chroma+1)-128;
            /* BT.601 studio-range integer conversion, native UV pair order. */
            if (Y<0) Y=0;
            p[0]=view_clip((298*Y+409*V+128)>>8);
            p[1]=view_clip((298*Y-100*U-208*V+128)>>8);
            p[2]=view_clip((298*Y+516*U+128)>>8);
        }
    }
    {
        struct shot_view after={0};
        if (!view_descriptor(&after,route,frame) || !view_same(&v,&after)) {
            v.reason=VP_CHANGED;
            if (!view_retries && view_context(&v,request)) {
                /* Still inside the native consumer: do not reuse this frame.
                 * Release normally and try one NEXT owned frame, same cache. */
                v.retries=++view_retries;v.cost=previous_cost+now()-time;
                view_latest=v;view_request_tick=now();goto unlock;
            }
            goto complete;
        }
    }
    if (!view_context(&v,request)) { v.reason=VP_CONTEXT;goto complete; }
    v.reason=VP_READY;__atomic_store_n(&view_valid,1,__ATOMIC_RELEASE);
complete:
    v.cost=previous_cost+now()-time;view_latest=v;
    {
        u32 expected=request;
        __atomic_compare_exchange_n(&view_request_id,&expected,0,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
unlock:
    __atomic_store_n(&view_lock,0,__ATOMIC_RELEASE);
}

static void view_cancel(u32 id)
{
    u32 expected=id;
    __atomic_compare_exchange_n(&view_request_id,&expected,0,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static void view_arm(u32 id,u32 kind,u32 output)
{
    current_attempt.vp=VP_NONE;current_attempt.vwhy=kind==2 ? 1 : kind==1 ? 2 : 0;
    if (kind) return; /* Playback is intentionally GUI-only; never borrow LV. */
    if (!view_hook) { current_attempt.vp=VP_HOOK;return; }
    if (__atomic_exchange_n(&view_lock,1,__ATOMIC_ACQUIRE)) { current_attempt.vp=VP_LOCKED;return; }
    __atomic_store_n(&view_valid,0,__ATOMIC_RELEASE);
    view_request_tick=now();view_request_output=output;view_retries=0;
    view_latest=(struct shot_view){.id=id,.reason=VP_PENDING,.output=output,.tick=view_request_tick};
    current_attempt.vp=VP_PENDING;
    __atomic_store_n(&view_request_id,id,__ATOMIC_RELEASE);
    __atomic_store_n(&view_lock,0,__ATOMIC_RELEASE);
}
static int view_waiting(void)
{
    u32 id=current_attempt.id;
    if (!id || __atomic_load_n(&view_request_id,__ATOMIC_ACQUIRE)!=id) return 0;
    /* 300 ms limits ACQUISITION only. The camera takes ~380 ms to convert;
     * expiring a request while its writer is active caused run9 VP_CONTEXT. */
    if (__atomic_load_n(&view_lock,__ATOMIC_ACQUIRE)) return 1;
    if ((u32)(now()-view_request_tick)<=VIEW_WAIT) return 1;
    /* Serialize expiry against the start of a frame, not two racy lock reads. */
    if (__atomic_exchange_n(&view_lock,1,__ATOMIC_ACQUIRE)) return 1;
    u32 waiting=__atomic_load_n(&view_request_id,__ATOMIC_ACQUIRE)==id &&
        (u32)(now()-view_request_tick)<=VIEW_WAIT;
    if (!waiting) view_cancel(id);
    __atomic_store_n(&view_lock,0,__ATOMIC_RELEASE);return waiting;
}
static void view_at_fn(void)
{
    u32 started=now();
    /* Yield this input task so the independent native display consumer can
     * acquire/convert before this Fn1 packet reaches native key subscribers.
     * No storage, no pinning borrowed pointers, no unbounded spin or mutex. */
    while (view_waiting() || __atomic_load_n(&view_lock,__ATOMIC_ACQUIRE)) {
        if ((u32)(now()-started)>=VIEW_FN_WAIT) { view_cancel(current_attempt.id);break; }
        CALL(0x103dc539u,void,u32)(1);
    }
}
/* Worker owns BUSY, cache writer has finished. Freeze one requested frame under
 * the already-frozen Fn1 GUI, before JPEG reuses the same tail. */
static int view_finish(void)
{
    if (snapshot_kind) { current_attempt.vp=VP_NONE;current_attempt.vwhy=snapshot_kind==2 ? 1 : 2;return 1; }
    struct shot_view v=view_latest;
    if (v.id!=current_attempt.id) return 1;
    current_attempt.vp=v.reason==VP_PENDING ? VP_STALE : v.reason;
    current_attempt.vguard=v.guard;current_attempt.vstop=v.stop;current_attempt.vretry=v.retries;
    current_attempt.vframe=v.frame;current_attempt.vfmt=v.format;current_attempt.vw=v.width;
    current_attempt.vh=v.height;current_attempt.vrows=v.rows;current_attempt.vpitch=v.pitch;current_attempt.vage=now()-v.tick;
    current_attempt.vtype=v.type;current_attempt.vy=v.y;current_attempt.vuv=v.uv;
    current_attempt.vl=v.left;current_attempt.vt=v.top;current_attempt.vdx=v.dx;current_attempt.vdy=v.dy;
    current_attempt.vdw=v.dw;current_attempt.vdh=v.dh;current_attempt.vms=v.cost;current_attempt.vcalls=view_calls;
    view_cancel(current_attempt.id);
    if (!__atomic_load_n(&view_valid,__ATOMIC_ACQUIRE) || v.reason!=VP_READY || v.output!=snapshot_output) return 1;
    if (snapshot_width!=VIEW_W || snapshot_height!=VIEW_H) {
        current_attempt.vp=VP_GEOMETRY;return 1; /* Refuse an unexpected snapshot geometry. */
    }
    unsigned char *background=view_pixels();
    for (u32 n=0;n<VIEW_BYTES;n+=4) {
        if (!(n&65535u) && !capture_idle()) { current_attempt.vp=VP_CONTEXT;current_attempt.vguard|=capture_guard();current_attempt.vstop|=16u;__atomic_store_n(&view_valid,0,__ATOMIC_RELEASE);return 0; }
        unsigned char *p=snapshot_file+HEADER+n;u32 alpha=p[3];
        for (u32 c=0;c<3;++c) p[c]=(p[c]*alpha+background[n+c]*(255-alpha)+127)/255;
        p[3]=255;
    }
    __atomic_store_n(&view_valid,0,__ATOMIC_RELEASE);return 1;
}
