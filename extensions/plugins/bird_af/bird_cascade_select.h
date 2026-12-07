/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_CASCADE_SELECT_H
#define Z72_BIRD_CASCADE_SELECT_H

#include "bird_direct_select.h"

struct bird_proposal { int x,y,score; unsigned left,top,step,side; };
struct bird_local { struct bird_direct_pick head,small; };

static struct bird_proposal bird_cascade_propose(const unsigned char *frame,unsigned left,unsigned top,
                                                 unsigned right,unsigned bottom)
{
    bird_cascade_input(frame,0,0,1,BIRD_BODY_W,BIRD_BODY_H,8);
    bird_cascade_forward(BIRD_BODY_W,BIRD_BODY_H,bird_cascade_body_layers);
    struct bird_proposal pick={.score=-32768};
    int rx=0,ry=0;
    for (unsigned y=0;y<BIRD_BODY_H;++y) for (unsigned x=0;x<BIRD_BODY_W;++x) {
        const int16_t *p=&bird_cascade_output[8*(y*BIRD_BODY_W+x)];
        if (p[0]<=pick.score) continue;
        int px=bird_fixed_clamp(8*x+2*bird_direct_offset(p[1]),0,BIRD_FRAME_W-1);
        int py=bird_fixed_clamp(8*y+2*bird_direct_offset(p[2]),0,BIRD_FRAME_H-1);
        int half_w=(int)bird_cascade_extent(p[3])/2,half_h=(int)bird_cascade_extent(p[4])/2;
        if (px+half_w<(int)left || px-half_w>=(int)right || py+half_h<(int)top || py-half_h>=(int)bottom) continue;
        rx=half_w;
        ry=half_h;
        pick=(struct bird_proposal){px,py,p[0],0,0,(p[3]>=1380 || p[4]>=1380) ? 2u : 1u,
                                    (unsigned)(2*(rx>ry ? rx : ry))};
    }
    if (!pick.step) return pick;
    int cx=pick.x,cy=pick.y,hint=-2048;
    int x0=bird_fixed_clamp((pick.x-rx-8)/8,0,BIRD_BODY_W-1),x1=bird_fixed_clamp((pick.x+rx+8)/8,0,BIRD_BODY_W-1);
    int y0=bird_fixed_clamp((pick.y-ry-8)/8,0,BIRD_BODY_H-1),y1=bird_fixed_clamp((pick.y+ry+8)/8,0,BIRD_BODY_H-1);
    for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
        const int16_t *q=&bird_cascade_output[8*(y*BIRD_BODY_W+x)+5];
        if (q[0]>hint) {
            hint=q[0];
            cx=8*x+2*bird_direct_offset(q[1]);
            cy=8*y+2*bird_direct_offset(q[2]);
        }
    }
    int extent=(int)(BIRD_HEAD_CROP*pick.step);
    cx=bird_fixed_clamp(cx,left,right-1u);
    cy=bird_fixed_clamp(cy,top,bottom-1u);
    pick.left=bird_fixed_clamp(cx-extent/2,0,BIRD_FRAME_W-extent);
    pick.top=bird_fixed_clamp(cy-extent/2,0,BIRD_FRAME_H-extent);
    return pick;
}

static inline struct bird_proposal bird_cascade_close_crop(struct bird_proposal body,
                                                          unsigned left,unsigned top,unsigned right,unsigned bottom)
{
    /* A large bird's original-pixel crop is centered on the body peak. The
     * initial wider crop is already centered on the separate head hint. */
    int x=bird_fixed_clamp(body.x,left,right-1u),y=bird_fixed_clamp(body.y,top,bottom-1u);
    body.left=bird_fixed_clamp(x-BIRD_HEAD_CROP/2,0,BIRD_FRAME_W-BIRD_HEAD_CROP);
    body.top=bird_fixed_clamp(y-BIRD_HEAD_CROP/2,0,BIRD_FRAME_H-BIRD_HEAD_CROP);
    body.step=1u;
    return body;
}

static struct bird_local bird_cascade_locate(const unsigned char *frame,const struct bird_proposal *proposal,
                                              unsigned left,unsigned top,unsigned right,unsigned bottom)
{
    unsigned ox=proposal->left,oy=proposal->top,step=proposal->step;
    bird_cascade_input(frame,ox,oy,step,BIRD_HEAD_GRID,BIRD_HEAD_GRID,4);
    bird_cascade_forward(BIRD_HEAD_GRID,BIRD_HEAD_GRID,bird_cascade_head_layers);
    struct bird_local pick={{0,0,0,-32768},{0,0,0,-32768}};
    for (unsigned y=0;y<BIRD_HEAD_GRID;++y) for (unsigned x=0;x<BIRD_HEAD_GRID;++x) {
        const int16_t *p=&bird_cascade_output[5*(y*BIRD_HEAD_GRID+x)];
        unsigned px=ox+step*(4*x+bird_direct_offset(p[1])),py=oy+step*(4*y+bird_direct_offset(p[2]));
        if (p[0]>pick.head.score && px>=left && px<right && py>=top && py<bottom)
            pick.head=(struct bird_direct_pick){px,py,step*bird_direct_size(p[3]),p[0]};
        px=ox+step*(4*x+2u);
        py=oy+step*(4*y+2u);
        /* A side of at most 32 already implies the original-resolution crop. */
        if (proposal->side<=32u && p[4]>pick.small.score && px>=left && px<right && py>=top && py<bottom)
            pick.small=(struct bird_direct_pick){px,py,8,p[4]};
    }
    return pick;
}

#endif
