/* SPDX-License-Identifier: MIT */
/* C 1.70 keeps the native scrollbar outside the moving list. Extend the
 * LCD crop into the adjacent track only for the lifetime of a swipe.
 * GuiMnu supplies the geometry. The display task never accesses widgets. */
#ifndef Z72_MENU_SCROLL_LIVE_THUMB_H
#define Z72_MENU_SCROLL_LIVE_THUMB_H

enum { LCD_WIDTH=1024, LCD_HEIGHT=682, TRACK_MAX_WIDTH=32 };
enum { TOUCH_BITMAP=0xb181d398u };
struct track_config {
    u32 bitmap;
    int height,last,slots,left,right,top,travel,length;
    u32 background[TRACK_MAX_WIDTH],foreground[TRACK_MAX_WIDTH];
};
static struct {
    u32 seq,origin_seq,bitmap,refreshes;
    int origin,pending_origin,pending_y,pending_valid;
    int visible;
    struct track_config cfg;
} track;
static u32 painted_seq;
static int painted_y,painted_top;

static void close_track(void)
{
    u32 s=__atomic_load_n(&track.seq,__ATOMIC_RELAXED);
    __atomic_store_n(&track.seq,s+1u,__ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&track.bitmap,0,__ATOMIC_RELEASE);
    track.cfg.bitmap=0;
    __atomic_store_n(&track.pending_valid,0,__ATOMIC_RELEASE);
    __atomic_store_n(&track.visible,-1,__ATOMIC_RELEASE);
    __atomic_store_n(&track.seq,s+2u,__ATOMIC_RELEASE);
}

static void track_begin_origin(int next_origin,int target_y)
{
    if (!__atomic_load_n(&track.bitmap,__ATOMIC_ACQUIRE)) return;
    u32 os=__atomic_load_n(&track.origin_seq,__ATOMIC_RELAXED);
    __atomic_store_n(&track.origin_seq,os+1u,__ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    track.pending_origin=next_origin;
    track.pending_y=target_y;
    track.pending_valid=1;
    __atomic_store_n(&track.origin_seq,os+2u,__ATOMIC_RELEASE);
}

static void track_finish_origin(int next_origin,int ok)
{
    if (!__atomic_load_n(&track.bitmap,__ATOMIC_ACQUIRE)) return;
    u32 os=__atomic_load_n(&track.origin_seq,__ATOMIC_RELAXED);
    __atomic_store_n(&track.origin_seq,os+1u,__ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    if (ok) track.origin=next_origin;
    track.pending_valid=0;
    __atomic_store_n(&track.origin_seq,os+2u,__ATOMIC_RELEASE);
}

/* Both the track and saved rows need non-cacheable OSD pixels. */
static int osd_surface(u32 bitmap,u32 bytes)
{
    if ((bitmap&3u) || bitmap<0xbd200000u || bitmap>0xc3e00000u-bytes) return 0;
    for (u32 section=bitmap>>20;section<=(bitmap+bytes-1)>>20;++section)
        if (WORD(0xb2b74000u+4*section)!=((section<<20)|0x14422u)) return 0;
    return 1;
}

static int track_surface(u32 bitmap,u32 width,u32 height)
{
    return width==LCD_WIDTH && height==3u*list.height && height<=3*LCD_HEIGHT &&
        bitmap==WORD(TOUCH_BITMAP) && bitmap==view->bitmap &&
        view->bitmap_size==(width|(height<<16)) && osd_surface(bitmap,width*height*4);
}

static int open_track(u32 bitmap,u32 width,u32 height)
{
    int edge=view->output.right;
    if (refresh_hook!=Z72_INLINE_READY || edge!=view->lcd.right ||
        edge<LCD_WIDTH-TRACK_MAX_WIDTH || edge>=LCD_WIDTH ||
        view->screen_size!=(LCD_WIDTH|(LCD_HEIGHT<<16)) ||
        view->source_size!=(720|(480<<16))) return 0;
    u32 root=WORD(list.page+0xc);
    if (!root || (WORD(WORD(list.page+0x28))&0x400000u)) return -1;
    u32 bar=CALL(0x10635cefu,u32,u32,u32)(7,root);
    if (!bar || WORD(bar+0x98) || WORD(bar+0xa0)!=(u32)(list.rows.last*list.pitch+1)) return -1;
    struct scroll_rect box=*(volatile struct scroll_rect *)(bar+0x10);
    int minimum=(short)HALF(bar+0xaa)-(short)HALF(bar+0xa6);
    int span=list.pitch*list.rows.slots,rows=box.bottom-box.y;
    if (box.x<view->bounds.right || box.right>720 || box.x>=box.right ||
        box.y<view->bounds.y || box.bottom>view->bounds.bottom ||
        rows<32 || minimum<0 || minimum>=rows) return -2;
    if (!track_surface(bitmap,width,height)) return -3;
    int length=scroll_thumb(rows,list.rows.last,minimum,list.rows.slots);
    struct track_config cfg={0};
    cfg.bitmap=bitmap;
    cfg.left=scroll_div(box.x*LCD_WIDTH,720);
    cfg.right=scroll_div(box.right*LCD_WIDTH+719,720);
    if (cfg.left<edge || cfg.right<=cfg.left || cfg.right>LCD_WIDTH ||
        cfg.right-cfg.left>TRACK_MAX_WIDTH) return -2;
    cfg.top=scroll_div((box.y-view->bounds.y)*list.height+span/2,span);
    cfg.length=scroll_div(length*list.height+span/2,span);
    cfg.travel=scroll_div(rows*list.height+span/2,span)-cfg.length;
    if (cfg.travel<=0 || cfg.top<0 || cfg.length<=0 ||
        cfg.top+cfg.travel+cfg.length>list.height) return -2;
    cfg.height=list.height;
    cfg.last=list.rows.last;
    cfg.slots=list.rows.slots;
    /* Copy actual thumb and track scanlines from the aligned center
     * slot. Preserve the native edge shading and leave both margins
     * outside the widget untouched. */
    const volatile u32 *pixels=(const volatile u32 *)bitmap+list.height*LCD_WIDTH;
    int mid=(cfg.left+cfg.right)/2,light=-1,dark=-1;
    for (int y=cfg.top+2;y<cfg.top+cfg.travel+cfg.length-2;y+=8) {
        u32 p=pixels[y*LCD_WIDTH+mid];
        if ((p&255u)>224 && ((p>>8)&255u)>224 && ((p>>16)&255u)>224) light=y;
        if ((p&255u)<192 && ((p>>8)&255u)<192 && ((p>>16)&255u)<192) dark=y;
        if (light>=0 && dark>=0) break;
    }
    for (int x=cfg.left;x<cfg.right;++x) {
        cfg.background[x-cfg.left]=dark>=0 ? pixels[dark*LCD_WIDTH+x] : 0xff606060u;
        cfg.foreground[x-cfg.left]=light>=0 ? pixels[light*LCD_WIDTH+x] : 0xffffffffu;
    }
    u32 s=__atomic_load_n(&track.seq,__ATOMIC_RELAXED);
    __atomic_store_n(&track.seq,s+1u,__ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    track.cfg=cfg;
    __atomic_store_n(&track.refreshes,0,__ATOMIC_RELAXED);
    __atomic_store_n(&track.origin,list.origin,__ATOMIC_RELEASE);
    __atomic_store_n(&track.pending_valid,0,__ATOMIC_RELEASE);
    __atomic_store_n(&track.visible,-1,__ATOMIC_RELEASE);
    __atomic_store_n(&track.bitmap,bitmap,__ATOMIC_RELEASE);
    __atomic_store_n(&track.seq,s+2u,__ATOMIC_RELEASE);
    return 1;
}

static int paint_track(u32 bitmap,int y,u32 bitmap_size)
{
    u32 s1=__atomic_load_n(&track.seq,__ATOMIC_ACQUIRE);
    if (s1&1u) return 0;
    struct track_config cfg=track.cfg;
    u32 os1=__atomic_load_n(&track.origin_seq,__ATOMIC_ACQUIRE);
    if (os1&1u) return 0;
    int origin=track.origin;
    int pending_origin=track.pending_origin;
    int pending_y=track.pending_y;
    int pending_valid=track.pending_valid;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&track.origin_seq,__ATOMIC_ACQUIRE)!=os1 ||
        __atomic_load_n(&track.seq,__ATOMIC_ACQUIRE)!=s1) return 0;
    if (!bitmap || bitmap!=cfg.bitmap || bitmap!=WORD(TOUCH_BITMAP) ||
        cfg.height<=0 || cfg.height>LCD_HEIGHT ||
        bitmap_size!=(LCD_WIDTH|((u32)(cfg.height*3)<<16)) ||
        y<0 || y>2*cfg.height ||
        cfg.left<0 || cfg.right>LCD_WIDTH || cfg.left>=cfg.right ||
        cfg.right-cfg.left>TRACK_MAX_WIDTH ||
        cfg.slots<=0 || cfg.last<=0 || cfg.travel<=0 ||
        cfg.top<0 || cfg.length<=0 || cfg.top+cfg.travel+cfg.length>cfg.height) return 0;
    if (pending_valid && y==pending_y) origin=pending_origin;
    int top=cfg.top+scroll_thumb_top(origin,y,cfg.height,cfg.slots,cfg.last,cfg.travel);
    int prev_y=painted_seq==s1 ? painted_y : -cfg.height;
    int old_top=painted_seq==s1 ? painted_top : -1;
    int step=y-prev_y;
    if (!step && old_top==top) return 1;
    /* Most of the moving strip was visible on the preceding refresh.
     * Only paint newly exposed lines or lines where the thumb changed. */
    volatile u32 *pixels=(volatile u32 *)bitmap+y*LCD_WIDTH;
    for (int line=0;line<cfg.height;++line) {
        int thumb=line>=top && line<top+cfg.length;
        int old=line+step;
        if (old>=0 && old<cfg.height && thumb==(old>=old_top && old<old_top+cfg.length)) continue;
        const u32 *row=thumb ? cfg.foreground : cfg.background;
        for (int x=cfg.left;x<cfg.right;++x)
            pixels[line*LCD_WIDTH+x]=row[x-cfg.left];
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (__atomic_load_n(&track.seq,__ATOMIC_ACQUIRE)==s1) {
        painted_seq=s1;
        painted_y=y;
        painted_top=top;
        __atomic_store_n(&track.visible,top,__ATOMIC_RELEASE);
    }
    return 1;
}

/* Called under Nikon's display lock after interpolation, just before
 * submission. No drawing service, task switch or card operation here. */
static void refresh_view(u32 channel)
{
    if (!channel && __atomic_load_n(&track.bitmap,__ATOMIC_ACQUIRE) &&
        WORD(TOUCH+0x18)==LIST_BOUNDS && !view->horizontal && view->bitmap==WORD(0xb1d66934u) &&
        HALF(0xb1d66940u)==LCD_WIDTH) {
        if (paint_track(WORD(0xb1d66934u),HALF(0xb1d6693eu),WORD(0xb1d66938u)))
            __atomic_fetch_add(&track.refreshes,1,__ATOMIC_RELEASE);
    }
    CALL(0x1057758du,void,u32)(channel);
}

#endif
