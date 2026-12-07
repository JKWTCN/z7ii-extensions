/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRCRAFT_MODEL_H
#define Z72_AIRCRAFT_MODEL_H

struct aircraft_box { int score; unsigned x,y,width,height; };

static unsigned aircraft_offset(int logit)
{
    /* Round 8*sigmoid(logit/512) to the nearest input pixel. */
    static const int16_t thresholds[]={-1386,-750,-403,-128,129,404,751,1387};
    unsigned offset=0;
    while (offset<8 && logit>=thresholds[offset]) ++offset;
    return offset;
}

static struct aircraft_box aircraft_propose(unsigned left,unsigned top,unsigned right,unsigned bottom)
{
    bird_cascade_forward(BIRD_BODY_W,BIRD_BODY_H,aircraft_layers);
    struct aircraft_box best={.score=-32768};
    for (unsigned y=0;y<BIRD_BODY_H;++y) for (unsigned x=0;x<BIRD_BODY_W;++x) {
        const int16_t *v=bird_cascade_output+8*(y*BIRD_BODY_W+x);
        if (v[0]<=best.score) continue;
        unsigned px=bird_fixed_clamp(8*x+aircraft_offset(v[1]),0,BIRD_FRAME_W-1);
        unsigned py=bird_fixed_clamp(8*y+aircraft_offset(v[2]),0,BIRD_FRAME_H-1);
        if (px<left || px>=right || py<top || py>=bottom) continue;
        best=(struct aircraft_box){v[0],px,py,bird_cascade_extent(v[3]),bird_cascade_extent(v[4])};
    }
    return best;
}
#endif
