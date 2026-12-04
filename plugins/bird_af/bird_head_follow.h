/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_HEAD_FOLLOW_H
#define Z72_BIRD_HEAD_FOLLOW_H

#include <stdint.h>

enum { HEAD_TRACK_WIDTH=384,HEAD_TRACK_HEIGHT=256,HEAD_TRACK_POINTS=64,
       HEAD_TRACK_INTERVAL=24,HEAD_TRACK_GRACE=65,HEAD_TRACK_EXPIRE=1800,
       HEAD_TRACK_LATE_RADIUS=20,HEAD_TRACK_RADIUS=12 };

struct bird_head_patch {
    int x,y,side;
    unsigned char pixels[HEAD_TRACK_POINTS];
};

struct bird_head_match {
    int x,y,error,anchor_error,cost;
    unsigned char pixels[HEAD_TRACK_POINTS];
};

static int bird_head_abs(int a) { return a<0 ? -a : a; }
static int bird_head_limit(int a,int low,int high) { return a<low ? low : a>high ? high : a; }

static int bird_head_sample(const unsigned char *frame,int x,int y,int side,unsigned char *pixels)
{
    int left=x-side/2,top=y-side/2;
    if (left<0 || top<0 || left+side>=HEAD_TRACK_WIDTH || top+side>=HEAD_TRACK_HEIGHT)
        return 0;
    int lo=255,hi=0;
    for (unsigned iy=0;iy<8u;++iy) {
        const unsigned char *row=frame+(top+(int)((2*iy+1u)*(unsigned)side/16u))*HEAD_TRACK_WIDTH+left;
        for (unsigned ix=0;ix<8u;++ix) {
            unsigned at=(2*ix+1u)*(unsigned)side/16u;
            int v=(row[at]+row[at+1]+row[at+HEAD_TRACK_WIDTH]+row[at+HEAD_TRACK_WIDTH+1]+2)>>2;
            *pixels++=(unsigned char)v;
            if (v<lo) lo=v;
            if (v>hi) hi=v;
        }
    }
    return hi-lo>=20;
}

static int bird_head_error(const unsigned char *sample,const unsigned char *reference)
{
    int sum=0;
    for (unsigned i=0;i<HEAD_TRACK_POINTS;++i)
        sum+=(int)sample[i]-reference[i];
    int offset=bird_head_limit((sum+32)>>6,-40,40),err=0;
    for (unsigned i=0;i<HEAD_TRACK_POINTS;++i)
        err+=bird_head_abs((int)sample[i]-reference[i]-offset);
    return err;
}

static void bird_head_compare(const unsigned char *frame,const struct bird_head_patch *patch,
    const unsigned char *anchor,int dx,int dy,int vx,int vy,int radius,struct bird_head_match *best)
{
    if (bird_head_abs(dx)>radius || bird_head_abs(dy)>radius) return;
    struct bird_head_match candidate;
    candidate.x=patch->x+dx;
    candidate.y=patch->y+dy;
    if (!bird_head_sample(frame,candidate.x,candidate.y,patch->side,candidate.pixels)) return;
    candidate.error=bird_head_error(candidate.pixels,patch->pixels);
    candidate.anchor_error=anchor ? bird_head_error(candidate.pixels,anchor) : candidate.error;
    candidate.cost=4*candidate.error+candidate.anchor_error+6*(bird_head_abs(dx-vx)+bird_head_abs(dy-vy));
    if (candidate.cost<best->cost) *best=candidate;
}

static int bird_head_track(const unsigned char *frame,const struct bird_head_patch *patch,
    const unsigned char *anchor,int vx,int vy,int radius,struct bird_head_match *best)
{
    best->cost=2147483647;
    bird_head_compare(frame,patch,anchor,vx,vy,vx,vy,radius,best);
    bird_head_compare(frame,patch,anchor,0,0,vx,vy,radius,best);
    if (best->cost<=2*HEAD_TRACK_POINTS) return 1;
    for (int dy=-radius;dy<=radius;dy+=4)
        for (int dx=-radius;dx<=radius;dx+=4)
            bird_head_compare(frame,patch,anchor,dx,dy,vx,vy,radius,best);
    if (best->cost==2147483647) return 0;
    for (int step=2;step;step/=2) {
        int x=best->x-patch->x,y=best->y-patch->y;
        for (int dy=-step;dy<=step;dy+=step)
            for (int dx=-step;dx<=step;dx+=step)
                if (dx || dy) bird_head_compare(frame,patch,anchor,x+dx,y+dy,vx,vy,radius,best);
    }
    return best->error<=10*HEAD_TRACK_POINTS && best->anchor_error<=17*HEAD_TRACK_POINTS;
}

static void bird_head_update(struct bird_head_patch *patch,const struct bird_head_match *match)
{
    patch->x=match->x;
    patch->y=match->y;
    if (match->error<=5*HEAD_TRACK_POINTS && match->anchor_error<=12*HEAD_TRACK_POINTS)
        for (unsigned i=0;i<HEAD_TRACK_POINTS;++i)
            patch->pixels[i]=(unsigned char)((3*patch->pixels[i]+match->pixels[i]+2)>>2);
}

#endif
