/* SPDX-License-Identifier: MIT */
#ifndef Z72_PEOPLE_FACE_SEARCH_H
#define Z72_PEOPLE_FACE_SEARCH_H

/* One target, one worker. Pico v6 signed pixel differences and Q12 leaves.
 * The generated trees are the pinned MIT-licensed Pico facefinder. */
#include <stdint.h>
#include "subject_af_types.h"
#include "subject_af_match.h"
#include "ridge.h"
#ifdef Z72_PEOPLE_PAIR
#include "pair_check.h"
#endif

enum {
    SEARCH_TREES=468, SEARCH_CACHE=8, SEARCH_PEAKS=12, SEARCH_Q=4096,
    SEARCH_BUDGET=65536, SEARCH_VERIFY_INTERVAL=4, SEARCH_RESCAN_INTERVAL=16,
    SEARCH_W=Z72_SUBJECT_AF_WIDTH, SEARCH_H=Z72_SUBJECT_AF_HEIGHT
};
struct search_tree {
    int8_t code[63][4], tau[64];
    int16_t leaf[64];
    int32_t threshold;
};
_Static_assert(sizeof(struct search_tree)==448, "Pico v6 tree layout");
#include <face_cascade.h>

struct search_peak { int x,y,size,score; };
struct search_state {
    /* The first trees see the most windows. Scale their offsets once per level. */
    int16_t offsets[SEARCH_CACHE][64][2];
    struct search_peak peaks[SEARCH_PEAKS];
    unsigned count,remaining,life;
    struct subject_patch seed;
    struct face_hit face;
};

static inline int search_offset(const int8_t *p,int size)
{
    /* Even sides <=144. Offset components are in [-size/2, size/2). */
    return ((p[0]*size)>>8)*SEARCH_W+((p[1]*size)>>8);
}

/* Meter the central third of each window before the first tree. A bright
 * sky and a shaded subject can use different thresholds in the same scan.
 * Drop the lightest and darkest tap to limit glare and isolated shadows. */
static unsigned search_shift(const uint8_t *center,int size)
{
    int d=(size+3)/6,lo=255,hi=0,sum=0;
#ifdef __clang__
#pragma clang loop unroll(full)
#endif
    for (int j=-1;j<=1;++j) {
        const uint8_t *row=center+j*d*SEARCH_W;
#ifdef __clang__
#pragma clang loop unroll(full)
#endif
        for (int i=-1;i<=1;++i) {
            int v=row[i*d];
            sum+=v;
            if (v<lo) lo=v;
            if (v>hi) hi=v;
        }
    }
    /* Scale signed thresholds for 1x, 2x or 4x gain on local midtones.
     * Preserve raw luma for the motion template, patch guard and eyes. */
    sum-=lo+hi;
    return sum<48*7 ? 2u : sum<96*7 ? 1u : 0u;
}

static void search_prepare(struct search_state *s,int size)
{
    for (int t=0;t<SEARCH_CACHE;++t)
        for (int i=1;i<64;++i) {
            const int8_t *p=search_trees[t].code[i-1];
            s->offsets[t][i][0]=(int16_t)search_offset(p,size);
            s->offsets[t][i][1]=(int16_t)search_offset(p+2,size);
        }
}

static int search_score(struct search_state *s,const uint8_t *center,int size)
{
    unsigned shift=search_shift(center,size);
    int sum=0;
    for (unsigned t=0;t<SEARCH_TREES;++t) {
        const struct search_tree *tree=search_trees+t;
        unsigned i=1;
        if (t<SEARCH_CACHE) {
            for (int k=0;k<6;++k) {
                const int16_t *o=s->offsets[t][i];
                i=2*i+(center[o[0]]-center[o[1]]<=(tree->tau[i]>>shift));
            }
        } else {
            for (int k=0;k<6;++k) {
                const int8_t *p=tree->code[i-1];
                int a=center[search_offset(p,size)],b=center[search_offset(p+2,size)];
                i=2*i+(a-b<=(tree->tau[i]>>shift));
            }
        }
        sum+=tree->leaf[i-64];
        if (sum<=tree->threshold) {
            s->remaining-=t+1;
            return 0;
        }
    }
    s->remaining-=SEARCH_TREES;
    return sum-search_trees[SEARCH_TREES-1].threshold;
}

static void search_insert(struct search_state *s,int x,int y,int size,int score)
{
    unsigned i=s->count;
    if (i==SEARCH_PEAKS && score<=s->peaks[i-1].score) return;
    if (i<SEARCH_PEAKS) ++s->count;
    else --i;
    while (i && score>s->peaks[i-1].score) {
        s->peaks[i]=s->peaks[i-1];
        --i;
    }
    s->peaks[i]=(struct search_peak){x,y,size,score};
}

/* Average up to four windows near the best response. A lone window needs a
 * higher margin. Map the square to the narrower face crop used by ridge. */
static int search_box(const struct search_state *s,const struct z72_subject_af_roi *roi,
                      struct face_hit *box)
{
    const struct search_peak *p=s->peaks;
    if (!s->count || p->score<3*SEARCH_Q) return 0;
    int x=0,y=0,size=0,n=0;
    for (unsigned i=0;i<s->count && n<4;++i) {
        if (4*subject_patch_abs(p[i].x-p->x)>p->size ||
            4*subject_patch_abs(p[i].y-p->y)>p->size ||
            3*subject_patch_abs(p[i].size-p->size)>p->size) continue;
        x+=p[i].x;
        y+=p[i].y;
        size+=p[i].size;
        ++n;
    }
    if (n==1 && p->score<5*SEARCH_Q) return 0;
    /* Small constant reciprocal table avoids a runtime division helper. */
    static const int reciprocal[]={0,4096,2048,1365,1024};
    x=(x*reciprocal[n]+2048)>>12;
    y=(y*reciprocal[n]+2048)>>12;
    size=(size*reciprocal[n]+2048)>>12;
    y+=size/16;
    int w=(size*4+2)/5,h=size;
    if (w<16) w=16;
    if (y+h/2>=SEARCH_H) h=2*(SEARCH_H-1-y);
    if (!z72_subject_af_contains(roi,x,y)) return 0;
    *box=(struct face_hit){x,y,w,h,p->score};
    return 1;
}

/* A loose, symmetric contrast test before paying for the small-window
 * cascade. Coordinates are fractions of the square head window. Pool
 * both sides so a face lit from one side can still pass. */
static inline int search_shape(const uint8_t *center,int size)
{
    int d=(3*size+8)/16,outer=(6*size+8)/16;
    const uint8_t *brow=center-((5*size+8)/16)*SEARCH_W;
    const uint8_t *temple=center-((4*size+8)/16)*SEARCH_W;
    const uint8_t *eye=center-((2*size+8)/16)*SEARCH_W;
    const uint8_t *cheek=center+((size+8)/16)*SEARCH_W;
    int eyes=eye[-d]+eye[d];
    int light=2*brow[0]+cheek[-d]+cheek[d];
    int dark=eyes+temple[-outer]+temple[outer];
    /* The densest scales need more separation. Scale the required
     * difference with local brightness, with a floor for flat areas. */
    return light>2*eyes && light-dark>4+(dark>>(size<=28 ? 2 : 3));
}

/* A grid can straddle a face. Retry the best rejected window once, at
 * three scales. Require two fresh, strong votes and a high peak. The
 * original grid point cannot vote again, even at a scale boundary. */
static int search_refine(struct search_state *s,const uint8_t *frame,
                         const struct z72_subject_af_roi *roi,struct face_hit *box)
{
    if (!s->count || s->remaining<SEARCH_TREES) return 0;
    const struct search_peak p=s->peaks[0];
    int step=(p.size+8)/16,delta=(step+1)&~1;
    int votes=0;
    for (int level=0;level<3;++level) {
        int size=p.size+(level==1 ? -delta : level==2 ? delta : 0);
        if (size<18 || size>144) continue;
        int r=size/2;
        search_prepare(s,size);
        for (int dy=-1;dy<=1;++dy)
            for (int dx=-1;dx<=1;++dx) {
                if (!level && !dx && !dy) continue;
                int x=p.x+step*dx,y=p.y+step*dy;
                if (x<r || x>SEARCH_W-r || y<r || y>SEARCH_H-r ||
                    !z72_subject_af_contains(roi,x,y+size/16)) continue;
                if (s->remaining<SEARCH_TREES) goto done;
                int score=search_score(s,frame+y*SEARCH_W+x,size);
                if (score>=3*SEARCH_Q) ++votes;
                if (score>0) search_insert(s,x,y,size,score);
            }
    }
done:
    return votes>=2 && s->peaks[0].score>=5*SEARCH_Q && search_box(s,roi,box);
}

static int search_scan(struct search_state *s,const uint8_t *frame,
                       const struct z72_subject_af_roi *roi,struct face_hit *box)
{
    /* Match the stride to each level. The 22 and 18 px windows dominate
     * the scan area, so keep at least three pixels between tests. */
    static const struct { uint8_t side,step; } levels[]={
        {144,23},{120,19},{100,16},{84,13},{70,11},{58,9},
        {48,7},{40,6},{34,5},{28,4},{22,4},{18,3}
    };
    s->count=0;
    if (roi->left>=roi->right || roi->right>SEARCH_W ||
        roi->top>=roi->bottom || roi->bottom>SEARCH_H) return 0;
    /* Skip uniformly dark or blank frames. Stop sampling as soon as the
     * same luma span required by the final patch check is present. */
    int lo=255,hi=0;
    for (int i=0;i<SEARCH_H*SEARCH_W && hi-lo<20;i+=17) {
        if (frame[i]<lo) lo=frame[i];
        if (frame[i]>hi) hi=frame[i];
    }
    if (hi-lo<20) return 0;
    for (unsigned level=0;level<sizeof(levels)/sizeof(levels[0]);++level) {
        int size=levels[level].side,r=size/2,step=levels[level].step;
        int x0=subject_patch_limit(roi->left,r,SEARCH_W);
        int y0=subject_patch_limit((int)roi->top-size/16,r,SEARCH_H);
        int x1=subject_patch_limit((int)roi->right-1,0,SEARCH_W-r);
        int y1=subject_patch_limit((int)roi->bottom-1-size/16,0,SEARCH_H-r);
        if (x1<x0 || y1<y0) continue;
        search_prepare(s,size);
        for (int y=y0;y<=y1;y+=step)
            for (int x=x0;x<=x1;x+=step) {
                /* Reserve a whole cascade so partial scores can never win. */
                if (s->remaining<SEARCH_TREES) return search_box(s,roi,box);
                const uint8_t *center=frame+y*SEARCH_W+x;
                if (size<=48 && !search_shape(center,size)) continue;
                int score=search_score(s,center,size);
                if (score>0) search_insert(s,x,y,size,score);
            }
        if (s->count && s->peaks[0].score>=7*SEARCH_Q) break;
    }
    return search_box(s,roi,box) || search_refine(s,frame,roi,box);
}

enum { SEARCH_MISS, SEARCH_FOUND, SEARCH_TRACKED, SEARCH_VERIFIED };

/* Verify at the original winning window translated by the patch motion.
 * Keeping the original scale and template prevents cumulative updates. */
static int search_verify(struct search_state *s,const uint8_t *frame,int x,int y)
{
    const struct search_peak *p=s->peaks;
    int cx=p->x+x-(int)s->face.x,cy=p->y+y-(int)s->face.y,r=p->size/2;
    if (cx<r || cx>SEARCH_W-r || cy<r || cy>SEARCH_H-r) return 0;
    search_prepare(s,p->size);
    return search_score(s,frame+cy*SEARCH_W+cx,p->size)>=3*SEARCH_Q;
}

/* Caller invalidates life on mode, focus, area, ROI or timing discontinuity.
 * Move the sampling centre but keep the original template to limit drift.
 * Always rescan on a failed match. Never reuse the previous eye points. */
static int search_face(struct search_state *s,const uint8_t *frame,
                       const struct z72_subject_af_roi *roi,struct face_hit *box)
{
    s->remaining=SEARCH_BUDGET;
    if (s->life) {
        struct subject_patch_match m;
        int rx=(int)s->face.width/2,ry=(int)s->face.height/2;
        int verify=s->life%SEARCH_VERIFY_INTERVAL==0;
        if (subject_patch_track(frame,&s->seed,0,0,0,SUBJECT_TRACK_RADIUS,&m) &&
            m.x>=rx && m.x+rx<SEARCH_W && m.y>=ry && m.y+ry<SEARCH_H &&
            z72_subject_af_contains(roi,m.x,m.y) &&
            (!verify || search_verify(s,frame,m.x,m.y))) {
            s->seed.x=m.x;
            s->seed.y=m.y;
            *box=s->face;
            box->x=m.x;
            box->y=m.y;
            --s->life;
            return verify ? SEARCH_VERIFIED : SEARCH_TRACKED;
        }
        s->life=0;
    }
    if (!search_scan(s,frame,roi,box)) return SEARCH_MISS;
    s->face=*box;
    s->seed.x=box->x;
    s->seed.y=box->y;
    s->seed.side=subject_patch_limit(box->width,16,40);
    if (subject_patch_sample(frame,s->seed.x,s->seed.y,s->seed.side,s->seed.pixels))
        s->life=SEARCH_RESCAN_INTERVAL-1;
    return SEARCH_FOUND;
}

/* Keep small detections face-only. A 24 px minimum eye crop would include
 * extra background. Try three nearby widths on larger faces. */
static int search_eyes(const uint8_t *frame,const struct face_hit *box,
                       const struct z72_subject_af_roi *roi,const int8_t table[RIDGE_CELLS][16],
                       int gate,struct ridge_workspace *work,struct ridge_peak pair[2])
{
    if (box->width<24) return 0;
    static const int percent[]={90,80,105};
    struct ridge_peak candidates[3][2];
    int score[3],width=(int)box->width;
#ifndef Z72_PEOPLE_PAIR
    int best=0;
#endif
    for (int i=0;i<3;++i) {
        int w=subject_patch_limit((width*percent[i]+50)/100,24,128);
        int h=subject_patch_limit((int)box->height,1,(w*14+5)/10);
        int y=(int)box->y+(i==1 ? (width+12)/25 : 0);
        score[i]=ridge_pair(frame,box->x,y,w,h,roi,table,work,candidates[i]);
#ifdef Z72_PEOPLE_PAIR
        /* Strong peaks already passed geometry, texture and ROI checks. */
        if (score[i]>=gate*114/100) {
            for (int k=0;k<2;++k) pair[k]=candidates[i][k];
            return pair_sample(frame,pair[0].x,pair[0].y,pair[1].x,pair[1].y,work->aligned)
                && pair_visible(work->aligned);
        }
#else
        if (score[i]>score[best]) best=i;
#endif
    }
#ifdef Z72_PEOPLE_PAIR
    return pair_select(frame,work,gate,score,candidates,pair);
#else
    if (score[best]<gate) {
        int floor=(gate*82+99)/100;
        if (score[best]<floor) return 0;
        int agree=0;
        for (int i=0;i<3;++i) {
            if (i==best || score[i]<floor) continue;
            int count=0;
            for (int k=0;k<2;++k) {
                int dx=candidates[best][k].x-candidates[i][k].x;
                int dy=candidates[best][k].y-candidates[i][k].y;
                if (40000*(dx*dx+dy*dy)<=81*width*width) ++count;
            }
            if (count==2) agree=1;
        }
        if (!agree) return 0;
    }
    for (int k=0;k<2;++k) pair[k]=candidates[best][k];
    return 1;
#endif
}
#endif
