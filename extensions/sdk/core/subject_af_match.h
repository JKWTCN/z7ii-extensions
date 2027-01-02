/* SPDX-License-Identifier: MIT */
#ifndef Z72_SUBJECT_AF_MATCH_H
#define Z72_SUBJECT_AF_MATCH_H

#include <stdint.h>

enum { SUBJECT_TRACK_WIDTH=384,SUBJECT_TRACK_HEIGHT=256,SUBJECT_TRACK_POINTS=64,
       SUBJECT_TRACK_INTERVAL=24,SUBJECT_TRACK_GRACE=65,SUBJECT_TRACK_EXPIRE=1800,
       SUBJECT_TRACK_LATE_RADIUS=20,SUBJECT_TRACK_RADIUS=12 };

struct subject_patch {
    int x,y,side;
    unsigned char pixels[SUBJECT_TRACK_POINTS];
};

struct subject_patch_match {
    int x,y,error,anchor_error,cost;
    unsigned char pixels[SUBJECT_TRACK_POINTS];
};

static int subject_patch_abs(int a) { return a<0 ? -a : a; }
static int subject_patch_limit(int a,int low,int high) { return a<low ? low : a>high ? high : a; }

struct subject_plane { const unsigned char *pixels; int width,height; };

static int subject_patch_sample_in(const struct subject_plane *frame,int x,int y,int side,unsigned char *pixels)
{
    int left=x-side/2,top=y-side/2;
    if (left<0 || top<0 || left+side>=frame->width || top+side>=frame->height)
        return 0;
    int lo=255,hi=0;
    for (unsigned iy=0;iy<8u;++iy) {
        const unsigned char *row=frame->pixels+(top+(int)((2*iy+1u)*(unsigned)side/16u))*frame->width+left;
        for (unsigned ix=0;ix<8u;++ix) {
            unsigned at=(2*ix+1u)*(unsigned)side/16u;
            int v=(row[at]+row[at+1]+row[at+frame->width]+row[at+frame->width+1]+2)>>2;
            *pixels++=(unsigned char)v;
            if (v<lo) lo=v;
            if (v>hi) hi=v;
        }
    }
    return hi-lo>=20;
}

static inline int subject_patch_sample(const unsigned char *frame,int x,int y,int side,unsigned char *pixels)
{
    const struct subject_plane full={frame,SUBJECT_TRACK_WIDTH,SUBJECT_TRACK_HEIGHT};
    return subject_patch_sample_in(&full,x,y,side,pixels);
}

static int subject_patch_error(const unsigned char *sample,const unsigned char *reference)
{
    int sum=0;
    for (unsigned i=0;i<SUBJECT_TRACK_POINTS;++i)
        sum+=(int)sample[i]-reference[i];
    int offset=subject_patch_limit((sum+32)>>6,-40,40),err=0;
    for (unsigned i=0;i<SUBJECT_TRACK_POINTS;++i)
        err+=subject_patch_abs((int)sample[i]-reference[i]-offset);
    return err;
}

static void subject_patch_compare(const struct subject_plane *frame,const struct subject_patch *patch,
    const unsigned char *anchor,int dx,int dy,int vx,int vy,int radius,struct subject_patch_match *best)
{
    if (subject_patch_abs(dx)>radius || subject_patch_abs(dy)>radius) return;
    struct subject_patch_match candidate;
    candidate.x=patch->x+dx;
    candidate.y=patch->y+dy;
    if (!subject_patch_sample_in(frame,candidate.x,candidate.y,patch->side,candidate.pixels)) return;
    candidate.error=subject_patch_error(candidate.pixels,patch->pixels);
    candidate.anchor_error=anchor ? subject_patch_error(candidate.pixels,anchor) : candidate.error;
    candidate.cost=4*candidate.error+candidate.anchor_error+6*(subject_patch_abs(dx-vx)+subject_patch_abs(dy-vy));
    if (candidate.cost<best->cost) *best=candidate;
}

static int subject_patch_track_in(const struct subject_plane *frame,const struct subject_patch *patch,
    const unsigned char *anchor,int vx,int vy,int radius,struct subject_patch_match *best)
{
    best->cost=2147483647;
    subject_patch_compare(frame,patch,anchor,vx,vy,vx,vy,radius,best);
    subject_patch_compare(frame,patch,anchor,0,0,vx,vy,radius,best);
    if (best->cost<=2*SUBJECT_TRACK_POINTS) return 1;
    for (int dy=-radius;dy<=radius;dy+=4)
        for (int dx=-radius;dx<=radius;dx+=4)
            subject_patch_compare(frame,patch,anchor,dx,dy,vx,vy,radius,best);
    if (best->cost==2147483647) return 0;
    for (int step=2;step;step/=2) {
        int x=best->x-patch->x,y=best->y-patch->y;
        for (int dy=-step;dy<=step;dy+=step)
            for (int dx=-step;dx<=step;dx+=step)
                if (dx || dy) subject_patch_compare(frame,patch,anchor,x+dx,y+dy,vx,vy,radius,best);
    }
    return best->error<=10*SUBJECT_TRACK_POINTS && best->anchor_error<=17*SUBJECT_TRACK_POINTS;
}

static inline int subject_patch_track(const unsigned char *frame,const struct subject_patch *patch,
    const unsigned char *anchor,int vx,int vy,int radius,struct subject_patch_match *best)
{
    const struct subject_plane full={frame,SUBJECT_TRACK_WIDTH,SUBJECT_TRACK_HEIGHT};
    return subject_patch_track_in(&full,patch,anchor,vx,vy,radius,best);
}

static inline void subject_patch_update(struct subject_patch *patch,const struct subject_patch_match *match)
{
    patch->x=match->x;
    patch->y=match->y;
    if (match->error<=5*SUBJECT_TRACK_POINTS && match->anchor_error<=12*SUBJECT_TRACK_POINTS)
        for (unsigned i=0;i<SUBJECT_TRACK_POINTS;++i)
            patch->pixels[i]=(unsigned char)((3*patch->pixels[i]+match->pixels[i]+2)>>2);
}

/* Copy only the patch+radius bounding box from an uncached DMA plane via
 * 32-bit word loads into cached RAM. Preserves exact boundary checks. */
static inline int subject_patch_crop_window(const struct subject_plane *frame,
    const struct subject_patch *patch,int radius,uint32_t *crop_words,unsigned crop_bytes,
    struct subject_plane *view,struct subject_patch *local,int *out_x0,int *out_y0)
{
    int half=patch->side/2;
    int x0=patch->x-radius-half;
    int x1=patch->x+radius-half+patch->side+1;
    int y0=patch->y-radius-half;
    int y1=patch->y+radius-half+patch->side+1;
    if (x0<0) x0=0;
    if (x1>frame->width) x1=frame->width;
    if (y0<0) y0=0;
    if (y1>frame->height) y1=frame->height;
    x0&=~3;
    x1=(x1+3)&~3;
    if (x1>frame->width) x1=frame->width&~3;
    if (x0>=x1 || y0>=y1) return 0;
    unsigned w=(unsigned)(x1-x0),h=(unsigned)(y1-y0);
    if (((uintptr_t)frame->pixels&3u) || (frame->width&3) || w*h>crop_bytes) {
        *view=*frame;
        *local=*patch;
        *out_x0=0;
        *out_y0=0;
        return 1;
    }
    unsigned words=w>>2u;
    for (unsigned y=0;y<h;++y) {
        const volatile uint32_t *row=(const volatile uint32_t *)(frame->pixels+((unsigned)y0+y)*(unsigned)frame->width+(unsigned)x0);
        uint32_t *dst=crop_words+y*words;
        for (unsigned i=0;i<words;++i) dst[i]=row[i];
    }
    *view=(struct subject_plane){(const unsigned char *)crop_words,(int)w,(int)h};
    *local=*patch;
    local->x-=x0;
    local->y-=y0;
    *out_x0=x0;
    *out_y0=y0;
    return 1;
}

#endif
