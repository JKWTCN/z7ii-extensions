/* SPDX-License-Identifier: MIT */
/* Data-free bounds and arithmetic checks. Compile with ASan and UBSan. */
#include <assert.h>
#include <limits.h>
#include <string.h>
#include "ridge.h"

static uint8_t frame[384 * 256];
static struct ridge_workspace work;
static int8_t table[RIDGE_CELLS][16];
static const struct z72_subject_af_roi full = {0, 0, 384, 256};

#ifdef TEST_SEARCH
#include "people_twostage_infer.h"
#include "face_search.h"

#ifdef Z72_PEOPLE_PAIR
static void check_context(void)
{
    uint8_t image[PAIR_HEIGHT][PAIR_WIDTH];
    memset(image,100,sizeof(image));
    assert(!pair_context(image));
    /* Shaded left eye, bright right eye, textured bridge. */
    for (int j=0;j<PAIR_HEIGHT;++j)
        for (int i=0;i<PAIR_WIDTH;++i) {
            int lid=j>=7 && j<=9;
            image[j][i]=(uint8_t)(i<12 ? (lid ? 40 : 70+j) :
                                   i>16 ? (lid ? 80 : 190+j) : 110+3*j);
        }
    assert(pair_context(image));
    for (int j=6;j<=10;++j) memset(&image[j][12],140,5);
    assert(!pair_context(image)); /* Flat bridge */
    image[6][14]=120;
    assert(pair_context(image));
    for (int j=6;j<=10;++j) memset(&image[j][12],40+2*j,5);
    assert(!pair_context(image)); /* Dark band across the face */
    for (int j=6;j<=10;++j) memset(&image[j][12],110+3*j,5);
    for (int j=3;j<=5;++j) memset(&image[j][4],38,5);
    assert(!pair_context(image)); /* Dark above one peak */
    for (int j=3;j<=5;++j) memset(&image[j][4],70,5);
    assert(pair_context(image));
    for (int j=12;j<PAIR_HEIGHT;++j) memset(&image[j][20],200,5);
    assert(!pair_context(image)); /* Brow over a covered eye */
    for (int j=0;j<PAIR_HEIGHT;++j) memset(&image[j][17],80,11);
    assert(!pair_context(image)); /* Covered right eye */
}

#ifdef PAIR_STEP_Q16
static void check_correction(void)
{
    assert(!pair_direction(65536,PAIR_STEP_Q16));
    assert(!pair_direction(-65536,PAIR_STEP_Q16));
    assert(pair_direction(65537,PAIR_STEP_Q16)==1);
    assert(pair_direction(-65537,PAIR_STEP_Q16)==-1);
    int n=2048*PAIR_GAIN;
    assert(!pair_improves(0,n,999*2048,n));
    assert(!pair_improves(850*2048,n,1000*2048,n));
    assert(pair_improves(849*2048,n,1000*2048,n));
    assert(!pair_improves(0,n,1000*2048,3*PAIR_CELLS-1));

    const struct face_hit box={100,100,32,36,0};
    const struct ridge_peak pair[2]={{92,100,5},{108,100,6}};
    struct ridge_peak next[2];
    const int zero[4]={0},wide[4]={-20000000,20000000,20000000,-20000000};
    assert(!search_propose(&box,&full,pair,zero,2000,next));
    assert(search_propose(&box,&full,pair,wide,2000,next));
    assert(next[0].x==91 && next[0].y==101 && next[0].score==5);
    assert(next[1].x==109 && next[1].y==99 && next[1].score==6);
    const struct z72_subject_af_roi narrow={90,98,109,102};
    assert(!search_propose(&box,&narrow,pair,wide,2000,next));
    const struct face_hit small={100,100,18,36,0};
    assert(!search_propose(&small,&full,pair,wide,2000,next));
    struct ridge_peak kept[2]={pair[0],pair[1]};
    memset(frame,0,sizeof(frame));
    search_correct(frame,&box,&full,&work,kept,0);
    assert(!memcmp(kept,pair,sizeof(kept)));
}
#endif

static void check_pair(void)
{
    check_context();
#ifdef PAIR_STEP_Q16
    check_correction();
#endif
    assert(sizeof(work)==1252);
    assert(!pair_sample(frame,INT_MIN,0,INT_MAX,0,work.aligned));
    assert(!pair_sample(frame,20,20,20,20,work.aligned));
    assert(!pair_sample(frame,80,100,88,110,work.aligned));
    assert(!pair_sample(frame,8,8,40,8,work.aligned));
    assert(!pair_sample(frame,350,240,382,240,work.aligned));
    for (int y=0; y<256; ++y)
        for (int x=0; x<384; ++x) frame[y*384+x]=(uint8_t)((x+y)&255);
    for (int dy=-8; dy<=8; ++dy) {
        assert(pair_sample(frame,124,100,140,100+dy,work.aligned));
        assert(work.aligned[8][6]==frame[100*384+124]);
        assert(work.aligned[8][22]==frame[(100+dy)*384+140]);
    }
    assert(pair_sample(frame,6,8,22,8,work.aligned));
    assert(pair_visible(work.aligned));
    for (int y=6; y<10; ++y) memset(&work.aligned[y][4], 80, 4);
    assert(!pair_visible(work.aligned));
    for (int y=0;y<PAIR_HEIGHT;++y)
        for (int x=0;x<PAIR_WIDTH;++x)
            work.aligned[y][x]=(uint8_t)((x+y)*(x<12 ? 1 : 5));
    assert(pair_visible(work.aligned));
    for (int y=0;y<PAIR_HEIGHT;++y) memset(work.aligned[y],7,12);
    assert(!pair_visible(work.aligned));
    assert(pair_sample(frame,360,246,376,246,work.aligned));
    assert(!pair_sample(frame,361,246,377,246,work.aligned));
    assert(!pair_sample(frame,360,247,376,247,work.aligned));
    memset(frame,0,sizeof(frame));
    struct ridge_peak candidates[3][2]={{{90,100,0},{122,100,0}}},out[2];
    int scores[3]={3100,-32768,-32768};
    assert(!pair_select(frame,&work,3166,scores,candidates,1,out));
    struct face_hit box={106,116,80,100,0};
    candidates[0][0].score=800;
    assert(!search_single(&box,candidates,out));
    candidates[1][0]=(struct ridge_peak){94,100,650};
    assert(search_single(&box,candidates,out)==1 && out[0].x==90);
    candidates[1][0].x++;
    assert(!search_single(&box,candidates,out));
    candidates[0][1].score=900;
    candidates[1][1]=(struct ridge_peak){123,100,680};
    assert(search_single(&box,candidates,out)==2 && out[1].x==122);
    box.width=22;
    candidates[0][1]=candidates[2][1]=(struct ridge_peak){110,112,900};
    assert(!search_single(&box,candidates,out));
    for (unsigned i=0;i<sizeof(frame);++i) frame[i]=(i&1) ? 255 : 0;
    for (int dx=5;dx<=96;++dx) {
        candidates[0][1].x=90+dx;
        candidates[0][1].y=100+dx/2;
        (void)pair_select(frame,&work,3166,scores,candidates,3,out);
    }
}
#endif

static void check_search(void)
{
    static struct search_state s;
    struct face_hit box;
    struct ridge_peak pair[2];
    const struct z72_subject_af_roi bad[] = {
        {0,0,0,256}, {1,2,384,2}, {0,0,385,256}, {0,0,384,UINT_MAX}
    };
    for (unsigned i=0; i<sizeof(bad)/sizeof(bad[0]); ++i)
        assert(!search_face(&s, frame, bad+i, &box));
    memset(frame, 0, sizeof(frame));
    s.phase=0;
    for (unsigned i=1;i<=4;++i) {
        assert(!search_face(&s, frame, &full, &box) && s.remaining==SEARCH_BUDGET);
        assert(s.phase==(i&3) && !s.life);
    }
    /* A borrowed box must expire before rechecking any stale cascade peak. */
    box=(struct face_hit){192,128,48,60,0};
    search_seed(&s,frame,&box,1);
    assert(!s.life);
    for (int y=0;y<256;++y)
        for (int x=0;x<384;++x) frame[y*384+x]=(uint8_t)(x*17+y*23+x*y);
    search_seed(&s,frame,&box,1);
    assert(s.borrowed && s.life==3);
    for (int i=0;i<3;++i) {
        assert(search_face(&s,frame,&full,&box)==SEARCH_TRACKED);
        assert(s.borrowed && s.remaining==SEARCH_BUDGET);
    }
    assert(!s.life);
    memset(frame,0,sizeof(frame));
    assert(!search_face(&s,frame,&full,&box) && !s.borrowed && s.phase==1);
    /* A shaded, a midtone and a sunlit subject in the same frame. */
    for (int y=0; y<256; ++y)
        for (int x=0; x<384; ++x)
            frame[y*384+x] = x<128 ? 28 : x<256 ? 55 : 170;
    frame[128*384+64]=255;
    frame[128*384+320]=0;
    assert(search_shift(frame+128*384+64,144)==2);
    assert(search_shift(frame+128*384+192,144)==1);
    assert(search_shift(frame+128*384+320,144)==0);
    uint8_t *center=frame+128*384+192;
    s.remaining=SEARCH_TREES-1;
    assert(!search_side_score(&s,center,32) && s.remaining==SEARCH_TREES-1);
    s.remaining=SEARCH_TREES;
    memset(frame,48,sizeof(frame));
    assert(!search_side_score(&s,center,32) && s.remaining==SEARCH_TREES);
    for (int j=-5;j<=5;j+=5) center[j*384+5]=192;
    (void)search_side_score(&s,center,32);
    assert(s.remaining<SEARCH_TREES);
    for (int i=0;i<2;++i) {
        int light=i ? 40 : 160;
        memset(frame,light,sizeof(frame));
        assert(!search_shape(center,32));
        /* At side 32 the eye samples are six pixels off the midline.
         * Contrast on either side can carry the check. */
        center[-4*384-6]=light/4;
        assert(search_shape(center,32));
        center[-4*384-6]=light;
        center[-4*384+6]=light/4;
        assert(search_shape(center,32));
        center[-4*384-6]=center[-4*384+6]=light+16;
        assert(!search_shape(center,32));
    }
    s.count=0;
    search_insert(&s,192,128,18,6*SEARCH_Q);
    assert(search_box(&s,&full,&box) && box.width==16);
    assert(!search_eyes(frame,&box,0,&full,table,0,&work,pair));
    s.remaining=SEARCH_TREES-1;
    assert(!search_refine(&s,frame,&full,&box) && s.remaining==SEARCH_TREES-1);
    unsigned state=27;
    for (int n=0; n<96; ++n) {
        for (unsigned i=0; i<sizeof(frame); ++i) {
            state=state*1664525u+1013904223u;
            frame[i]=state>>(24+n%3);
        }
        int x=n%2 ? 384-18 : 0, y=n%4<2 ? 0 : 256-18;
        struct z72_subject_af_roi roi={x,y,x+18,y+18};
        if (n%5==0) roi=full;
        s.life=0;
        if (search_face(&s, frame, &roi, &box)) {
            assert(z72_subject_af_contains(&roi, box.x, box.y));
            assert(box.width>=16 && box.width<=128);
        }
        assert(s.remaining<=SEARCH_BUDGET);
        /* Exercise the extreme possible windows even on random misses. */
        int side=18+2*(n%72);
        x=x ? 384-side/2 : side/2;
        y=y ? 256-side/2 : side/2;
        s.count=0;
        for (int k=0; k<24; ++k) search_insert(&s,x,y,side,(5+k)*SEARCH_Q);
        assert(s.count==SEARCH_PEAKS && search_box(&s,&full,&box));
        assert(box.x>=box.width/2 && box.x+box.width/2<384);
        assert(box.y>=box.height/2 && box.y+box.height/2<256);
        s.remaining=SEARCH_BUDGET;
        s.face=box;
        (void)search_shape(frame+y*384+x,side);
        (void)search_verify(&s,frame,box.x,box.y);
        assert(s.remaining<SEARCH_BUDGET);
        for (int borrowed=0;borrowed<=1;++borrowed)
            (void)search_eyes(frame,&box,borrowed,&full,table,3166,&work,pair);
        s.count=0;
        search_insert(&s,x,y,side,SEARCH_Q);
        unsigned before=s.remaining;
        (void)search_refine(&s,frame,&full,&box);
        assert(s.remaining<before);
    }
}
#endif

int main(void)
{
    struct ridge_peak pair[2];
    assert(!ridge_in_bounds(0, 0, 128, 128));
    assert(!ridge_in_bounds(192, 128, 23, 23));
    assert(!ridge_in_bounds(192, 128, 129, 129));
    assert(!ridge_in_bounds(192, 128, 24, UINT_MAX));
    assert(!ridge_in_bounds(UINT_MAX, 0, 64, 64));
    assert(ridge_pair(frame, 192, 128, 64, 64, &full, table, &work, pair) < 0);

    /* Only the centre tap scores. The 3x3 filter must keep its peak at
     * column 5, row 4, corresponding to (-7, -8) in face coordinates. */
    memset(&work, 0, sizeof(work));
    work.grid.code[4+6][5+6] = 1;
    table[24][1] = 120;
    struct ridge_peak peak = ridge_search(&work, table);
    assert(peak.x == -7 && peak.y == -8 && peak.score == 30);
    memset(table, 127, sizeof(table));
    assert(ridge_search(&work, table).score == 49 * 127);
    memset(table, -128, sizeof(table));
    assert(ridge_search(&work, table).score < 0);
    unsigned state = 72;
    for (unsigned i = 0; i < sizeof(frame); ++i) {
        state = state * 1664525u + 1013904223u;
        frame[i] = state >> 24;
    }
    for (unsigned w = 24; w <= 128; ++w) {
        unsigned r = (19 * w + 31) / 32;
        for (unsigned i = 0; i < 4; ++i) {
            unsigned x = i & 1 ? r : 382-r, y = i & 2 ? r : 254-r;
            assert(ridge_in_bounds(x, y, w, w));
            assert(!ridge_in_bounds(i & 1 ? x-1 : x+1, y, w, w));
            assert(!ridge_in_bounds(x, i & 2 ? y-1 : y+1, w, w));
            /* All-negative scores select a corner, including the outermost tap. */
            assert(ridge_pair(frame, x, y, w, w, &full, table, &work, pair) < 0);
        }
    }
    /* Check that a horizontal edge alone cannot certify an eye. */
    memset(frame, 0, sizeof(frame));
    memset(frame + 128*384, 128, 384);
    assert(!ridge_texture(frame, 192, 128, 64));
    frame[128*384 + 192] = 255;
    assert(ridge_texture(frame, 192, 128, 64));
#ifdef TEST_SEARCH
    check_search();
#ifdef Z72_PEOPLE_PAIR
    check_pair();
#endif
#endif
    return 0;
}
