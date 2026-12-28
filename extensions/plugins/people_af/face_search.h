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
    unsigned count,remaining,life,phase,borrowed;
    struct subject_patch seed;
    struct face_hit face;
};

static inline int search_offset(const int8_t *p,int size)
{
    /* Even sides <=160. Offset components are in [-size/2, size/2). */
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

/* Retry a rejected window only when the two sides have very different
 * illumination. Each column gain is the inverse of a linear transition
 * across the central third. Sample that ramp at 16 bin centres in Q5.
 * The rows model 2:1, 3:1 and 4:1 lighting, mirrored for the other side.
 * Never modify the raw frame used for motion matching or eye location. */
static int search_side_score(struct search_state *s,const uint8_t *center,int size)
{
    if (size<28 || s->remaining<SEARCH_TREES) return 0;
    int d=(size+3)/6;
    const uint8_t *left=center-d,*right=center+d;
    int a=left[-d*SEARCH_W]+left[0]+left[d*SEARCH_W];
    int b=right[-d*SEARCH_W]+right[0]+right[d*SEARCH_W];
    int bright=a>b ? a : b,dim=a>b ? b : a;
    if (dim<=36 || bright<=2*dim+48) return 0;
    static const uint8_t curve[6][16]={
        {64,64,64,64,64,62,53,46,40,36,33,32,32,32,32,32},
        {32,32,32,32,32,33,36,40,46,53,62,64,64,64,64,64},
        {96,96,96,96,96,90,67,53,44,37,33,32,32,32,32,32},
        {32,32,32,32,32,33,37,44,53,67,90,96,96,96,96,96},
        {128,128,128,128,128,117,77,58,46,38,33,32,32,32,32,32},
        {32,32,32,32,32,33,38,46,58,77,117,128,128,128,128,128}
    };
    int index=(a>b)+(2*bright>7*dim ? 4 : 2*bright>5*dim ? 2 : 0);
    const uint8_t *gain=curve[index];
    int scale=bright<3*48 ? 8 : bright<3*96 ? 16 : 32;
    int sum=0;
    for (unsigned t=0;t<SEARCH_TREES;++t) {
        const struct search_tree *tree=search_trees+t;
        unsigned i=1;
        for (int k=0;k<6;++k) {
            const int8_t *p=tree->code[i-1];
            int x=center[search_offset(p,size)]*gain[(128+p[1])>>4];
            int y=center[search_offset(p+2,size)]*gain[(128+p[3])>>4];
            i=2*i+(x-y<=tree->tau[i]*scale);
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
    if (light>2*eyes && light-dark>4+(dark>>(size<=28 ? 2 : 3))) return 1;
    /* For the 24–31 px target band a dark temple or hair crossing the
     * forehead can veto both eyes. Check cheek contrast on each side. */
    return size>=34 && size<=40 && cheek[-d]>eye[-d] && cheek[d]>eye[d] &&
           cheek[-d]+cheek[d]-eyes>10+eyes/6;
}

/* A grid can straddle a face. Retry the best rejected window once, at
 * three scales. Require fresh votes from distinct neighbours. The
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
        if (size<18 || size>160) continue;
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
                if (score>=2*SEARCH_Q) ++votes;
                if (score>0) search_insert(s,x,y,size,score);
            }
    }
done:
    /* Larger windows need more support to avoid spurious detail locks. */
    return votes>=(p.size<=58 || s->peaks[0].score>=5*SEARCH_Q ? 2 : 5) && search_box(s,roi,box);
}

static int search_scan(struct search_state *s,const uint8_t *frame,
                       const struct z72_subject_af_roi *roi,struct face_hit *box)
{
    /* Match the stride to each level. The 22 and 18 px windows dominate
     * the scan area, so keep at least three pixels between tests. */
    static const struct { uint8_t side,step; } levels[]={
        {160,26},{144,23},{120,19},{100,16},{84,13},{70,11},{58,9},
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
        /* After a miss, test the gaps between grid points on the next
         * frame. Keep narrow ROIs and the densest scales covered. */
        if (size>=28) {
            if ((s->phase&1) && x1-x0>=step) x0+=step/2;
            if ((s->phase&2) && y1-y0>=step) y0+=step/2;
        }
        search_prepare(s,size);
        for (int y=y0;y<=y1;y+=step)
            for (int x=x0;x<=x1;x+=step) {
                /* Reserve a whole cascade so partial scores can never win. */
                if (s->remaining<SEARCH_TREES) return search_box(s,roi,box);
                const uint8_t *center=frame+y*SEARCH_W+x;
                if (size<=48 && !search_shape(center,size)) continue;
                int score=search_score(s,center,size);
                if (!score) score=search_side_score(s,center,size);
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
    const uint8_t *center=frame+cy*SEARCH_W+cx;
    return search_score(s,center,p->size)>=3*SEARCH_Q ||
           search_side_score(s,center,p->size)>=3*SEARCH_Q;
}

/* A neural box has no cascade peak to recheck. Give it at most three
 * template matches, then return to a fresh independent search. */
static void search_seed(struct search_state *s,const uint8_t *frame,const struct face_hit *box,
                        unsigned borrowed)
{
    s->borrowed=borrowed;
    s->face=*box;
    s->seed.x=box->x;
    s->seed.y=box->y;
    s->seed.side=subject_patch_limit(box->width,16,40);
    s->life=0;
    if (subject_patch_sample(frame,s->seed.x,s->seed.y,s->seed.side,s->seed.pixels))
        s->life=(borrowed ? SEARCH_VERIFY_INTERVAL : SEARCH_RESCAN_INTERVAL)-1;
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
    s->borrowed=0;
    if (!search_scan(s,frame,roi,box)) {
        s->phase=(s->phase+1)&3;
        return SEARCH_MISS;
    }
    s->phase=0;
    search_seed(s,frame,box,0);
    return SEARCH_FOUND;
}

#ifdef Z72_PEOPLE_PAIR
/* When the eyes are offset by a turn, anchor one narrower crop on the
 * strongest peak. Use 36% of face width as the expected eye separation.
 * The inferred centre is only a sampling hint. Verify both measured eyes. */
static int search_recenter(const uint8_t *frame,const struct face_hit *box,
                           const struct z72_subject_af_roi *roi,const int8_t table[RIDGE_CELLS][16],
                           int gate,struct ridge_workspace *work,const struct ridge_peak peaks[3][2],
                           struct ridge_peak pair[2])
{
    int width=(int)box->width;
    if (width<28) return 0;
    int x=(int)box->x,best=0;
    for (int i=0;i<3;++i)
        for (int k=0;k<2;++k) {
            const struct ridge_peak *p=&peaks[i][k];
            if (p->score<=best) continue;
            best=p->score;
            x=p->x+(k ? -1 : 1)*((18*width+50)/100);
        }
    int offset=100*subject_patch_abs(x-(int)box->x);
    if (best<500 || offset<5*width || offset>18*width) return 0;
    int w=subject_patch_limit((80*width+50)/100,24,128);
    struct ridge_peak pts[1][2];
    int score=ridge_pair(frame,x,box->y,w,box->height,roi,table,work,pts[0]);
    if (score<gate*2/3) return 0;
    for (int k=0;k<2;++k)
        if (2*subject_patch_abs(pts[0][k].x-(int)box->x)>=width ||
            2*subject_patch_abs(pts[0][k].y-(int)box->y)>=(int)box->height) return 0;
    return pair_select(frame,work,gate,&score,pts,1,pair);
}

/* A turned head can put both eyes on one side of a neural head box.
 * Test two shifted centres only after the usual crops and anchor fail.
 * Both measured peaks must pass the texture, separation, roll, face
 * bounds and aligned-pair checks. */
static int search_turn(const uint8_t *frame,const struct face_hit *box,
                       const struct z72_subject_af_roi *roi,const int8_t table[RIDGE_CELLS][16],
                       int gate,struct ridge_workspace *work,struct ridge_peak pair[2])
{
    int width=box->width;
    if (width<24 || width>144) return 0;
    int w=subject_patch_limit((70*width+50)/100,24,128);
    int h=subject_patch_limit((int)box->height,1,(w*14+5)/10);
    int dx=(15*width+50)/100;
    int y=(int)box->y+(8*width+50)/100;
    struct ridge_peak pts[2][2];
    int scores[2];
    for (int i=0;i<2;++i) {
        int x=(int)box->x+(i ? dx : -dx);
        scores[i]=ridge_pair(frame,x,y,w,h,roi,table,work,pts[i]);
        if (scores[i]<gate*4/5) {
            scores[i]=-32768;
            continue;
        }
        for (int k=0;k<2;++k)
            if (2*subject_patch_abs(pts[i][k].x-(int)box->x)>=width ||
                2*subject_patch_abs(pts[i][k].y-(int)box->y)>=(int)box->height) scores[i]=-32768;
    }
    return pair_select(frame,work,gate,scores,pts,2,pair);
}

/* Only report a visible eye if two distinct crops agree on its position
 * within 5% of face width. Never mirror a point onto the occluded side. */
static int search_single(const struct face_hit *box,const struct ridge_peak peaks[3][2],
                         struct ridge_peak pair[2])
{
    int width=(int)box->width,top=0,mask=0;
    for (int k=0;k<2;++k)
        for (int i=0;i<3;++i) {
            const struct ridge_peak *p=&peaks[i][k];
            if (p->score<800) continue;
            int x=100*subject_patch_abs(p->x-(int)box->x);
            int y=100*((int)box->y-p->y);
            if (x<14*width || x>32*width || y<10*width || y>30*width) continue;
            for (int j=0;j<3;++j) {
                const struct ridge_peak *q=&peaks[j][k];
                if (i==j || q->score<650) continue;
                /* The first and last widths can both clamp to 24. */
                if (width<=23 && i!=1 && j!=1) continue;
                int dx=p->x-q->x,dy=p->y-q->y;
                if (400*(dx*dx+dy*dy)>width*width || p->score+q->score<=top) continue;
                top=p->score+q->score;
                mask=1<<k;
                pair[k]=*p;
            }
        }
    return mask;
}

/* Last resort after both the pair and single-eye paths abstain. Reuse
 * their three slots. Cascade crops tend to miss high, off-centre eyes.
 * A borrowed head box needs a lower, narrower band on a turned face. */
static int search_context(const uint8_t *frame,const struct face_hit *box,int borrowed,
                          const struct z72_subject_af_roi *roi,const int8_t table[RIDGE_CELLS][16],
                          int gate,struct ridge_workspace *work,struct ridge_peak pts[3][2],
                          struct ridge_peak pair[2])
{
    int width=box->width,peak[2]={0,0};
    if (width<20 || width>96) return 0;
    for (int i=0;i<3;++i)
        for (int k=0;k<2;++k)
            if (pts[i][k].score>peak[k]) peak[k]=pts[i][k].score;
    /* Need an anchor. If both sides already had strong peaks but the
     * pair and single tests disagreed, preserve that rejection. */
    if ((peak[0]<500 && peak[1]<500) || (peak[0]>=800 && peak[1]>=800)) return 0;
    int cx=box->x,cy=box->y;
    int w=subject_patch_limit(((borrowed ? 65 : 75)*width+50)/100,24,128);
    int h=subject_patch_limit((int)box->height,1,(w*14+5)/10);
    int step=((borrowed ? 17 : 10)*width+50)/100;
    int y=cy+(borrowed ? (13*width+50)/100 : -((6*width+50)/100));
    int scores[3];
    for (int i=0;i<3;++i) {
        struct ridge_peak *p=pts[i];
        int x=cx+(i-1)*step;
        int score=ridge_pair(frame,x,y,w,h,roi,table,work,p);
        scores[i]=-32768;
        if (score<gate/2 || p[0].score<375 || p[1].score<375) continue;
        int dx=p[1].x-p[0].x,dy=p[1].y-p[0].y;
        int up=2*cy-p[0].y-p[1].y;
        /* Separation 28–42% of face width, midpoint in the upper face. */
        if (100*dx<28*width || 100*dx>42*width || 3*subject_patch_abs(dy)>dx ||
            up<0 || 100*up>60*width ||
            100*subject_patch_abs(2*cx-p[0].x-p[1].x)>44*width) continue;
        scores[i]=score;
        for (int k=0;k<2;++k)
            if (2*subject_patch_abs(p[k].x-cx)>=width ||
                2*subject_patch_abs(p[k].y-cy)>=(int)box->height) scores[i]=-32768;
    }
    return pair_rank(frame,work,gate,scores,pts,3,pair,width);
}
#endif

/* Return an eye mask. Only the indicated slots have valid coordinates.
 * Keep 16–19 px faces for tracking. A 20–23 px face needs the verifier. */
#define SEARCH_EYE_MASK 1
#define SEARCH_BOX_ORIGIN 1
#ifdef PAIR_STEP_Q16
/* Rotate the predicted displacements back to AF pixels. Reject the whole
 * proposal if either eye leaves the face or the active AF area. */
static int search_propose(const struct face_hit *box,const struct z72_subject_af_roi *roi,
                          const struct ridge_peak pair[2],const int steps[4],int norm,
                          struct ridge_peak next[2])
{
    int dx=pair[1].x-pair[0].x,dy=pair[1].y-pair[0].y,moved=0;
    for (int k=0;k<2;++k) {
        int64_t u=steps[2*k],v=steps[2*k+1];
        int sx=pair_direction(u*dx-v*dy,norm);
        int sy=pair_direction(u*dy+v*dx,norm);
        int x=pair[k].x+sx,y=pair[k].y+sy;
        int rx=2*(x-(int)box->x),ry=2*(y-(int)box->y);
        if (rx<=-(int)box->width || rx>=(int)box->width ||
            ry<=-(int)box->height || ry>=(int)box->height ||
            !z72_subject_af_contains(roi,x,y)) return 0;
        next[k]=(struct ridge_peak){x,y,pair[k].score};
        moved|=sx!=0 || sy!=0;
    }
    return moved;
}

/* One attempt per accepted pair. The fast path still has its aligned
 * patch. Ranking several alternatives can leave a different one there. */
static void search_correct(const uint8_t *frame,const struct face_hit *box,
                           const struct z72_subject_af_roi *roi,struct ridge_workspace *work,
                           struct ridge_peak pair[2],int aligned)
{
    uint8_t (*image)[PAIR_WIDTH]=work->aligned;
    if (!aligned && !pair_sample(frame,pair[0].x,pair[0].y,pair[1].x,pair[1].y,image)) return;
    int steps[4]={0},n0,n1;
    int before=pair_features(image,&n0,steps);
    struct ridge_peak next[2];
    if (n0<3*PAIR_CELLS || !search_propose(box,roi,pair,steps,n0,next)) return;
    if (!pair_sample(frame,next[0].x,next[0].y,next[1].x,next[1].y,image) ||
        !pair_visible(image)) return;
    int after=pair_features(image,&n1,0);
    if (pair_improves(before,n0,after,n1))
        for (int k=0;k<2;++k) pair[k]=next[k];
}
#endif

static int search_eyes(const uint8_t *frame,const struct face_hit *box,int borrowed,
                       const struct z72_subject_af_roi *roi,const int8_t table[RIDGE_CELLS][16],
                       int gate,struct ridge_workspace *work,struct ridge_peak pair[2])
{
#ifdef Z72_PEOPLE_PAIR
    if (box->width<20) return 0;
#else
    if (box->width<24) return 0;
#endif
    /* Verified neural boxes include more of the head. Sample a narrower
     * eye band lower down without changing the AF box or tracking seed. */
    static const uint8_t percent[2][3]={{90,80,105},{90,70,95}};
    static const uint8_t down[2][3]={{0,4,0},{0,10,6}};
    struct ridge_peak candidates[3][2];
    int score[3],width=(int)box->width;
#ifndef Z72_PEOPLE_PAIR
    int best=0;
#endif
    for (int i=0;i<3;++i) {
        int w=subject_patch_limit((width*percent[!!borrowed][i]+50)/100,24,128);
        int h=subject_patch_limit((int)box->height,1,(w*14+5)/10);
        int y=(int)box->y+(width*down[!!borrowed][i]+50)/100;
#ifdef Z72_PEOPLE_PAIR
        score[i]=ridge_candidates(frame,box->x,y,w,h,roi,table,work,candidates[i],1);
        /* Strong peaks already passed geometry, texture and ROI checks. */
        const struct ridge_peak *p=candidates[i];
        if (score[i]>=gate*114/100 && pair_sample(frame,p[0].x,p[0].y,p[1].x,p[1].y,work->aligned)
            && pair_visible(work->aligned)) {
            for (int k=0;k<2;++k) pair[k]=p[k];
#ifdef PAIR_STEP_Q16
            search_correct(frame,box,roi,work,pair,1);
#endif
            return 3;
        }
#else
        score[i]=ridge_pair(frame,box->x,y,w,h,roi,table,work,candidates[i]);
        if (score[i]>score[best]) best=i;
#endif
    }
#ifdef Z72_PEOPLE_PAIR
    if (!pair_select(frame,work,gate,score,candidates,3,pair) &&
        !search_recenter(frame,box,roi,table,gate,work,candidates,pair) &&
        !(borrowed && search_turn(frame,box,roi,table,gate,work,pair))) {
        int single=search_single(box,candidates,pair);
        if (single) return single;
        if (!search_context(frame,box,borrowed,roi,table,gate,work,candidates,pair)) return 0;
    }
#ifdef PAIR_STEP_Q16
    search_correct(frame,box,roi,work,pair,0);
#endif
    return 3;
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
    return 3;
#endif
}
#endif
