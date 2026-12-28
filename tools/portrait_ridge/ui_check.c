/* SPDX-License-Identifier: MIT */
/* Compile separately to exercise the private callbacks together. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

#if defined(TEST_MENU)
#include "people_af/menu.c"

static u32 saved,fail,refreshed;
int extension_settings_save(const struct extension_settings_file *file,u32 value)
{
    if (fail || file!=&config || !file->valid(value)) return 0;
    saved=value;
    profiles[0].apply(&saved,1);
    return 1;
}
void z72_photo_menu_refresh_status(const struct z72_feature_setup *s) { refreshed+=s==&people_menu; }

static u32 pick(u32 row,u32 event)
{
    const u32 *maps=(const u32 *)choice.header[4];
    const u32 *actions=(const u32 *)maps[row];
    for (unsigned i=0;i<ROTATION_EVENTS;++i,actions+=4)
        if (actions[0]==event) return ((z72_menu_callback)actions[1])(0,0,0,0);
    return 2;
}

int test_eyes(void);
int test_only(void);
int test_search(void);
int test_luma(void);
int probe(void)
{
    profiles[0].apply(profiles[0].defaults,1);
    people_menu.prepare(3000,0,0,0);
    const u32 (*rows)[7]=(const void *)choice.header[3];
    CHECK(people_menu.group==Z72_PHOTO_GROUP && status()==0xd2 && selected_id()==rows[0][6]);
    CHECK(rows[0][0]==0x52f && rows[1][0]==0x530);
    CHECK(!pick(1,0x257) && !saved && !people_af_enabled_epoch() && status()==0xd1 && selected_id()==rows[1][6]);
    CHECK(!pick(0,0x25c) && saved==1 && refreshed==2);
#ifdef Z72_PEOPLE_RIDGE
    CHECK(people_menu.label_count==1+EXTRA && rows[2][0]==3001 && rows[3][0]==3002 && !valid(ROWS));
    CHECK(choice.header[5]==ROWS*0x10001 && Z72_SWITCH_WORD(choice.header[1])==ROWS);
    for (unsigned l=0;l<3;++l) CHECK(people_menu.label(l,1)[0] && people_menu.label(l,2)[0]);
    u32 normal=people_af_enabled_epoch();
    fail=1;
    CHECK(pick(2,0x257)==1 && refreshed==2 && people_af_enabled_epoch()==normal);
    fail=0;
    CHECK(!pick(2,0x27d) && saved==2 && status()==0xd2 && selected_id()==rows[2][6]);
    u32 trial=people_af_enabled_epoch();
    CHECK((trial&PEOPLE_MODE_MASK)==PEOPLE_RIDGE && trial!=normal);
    CHECK(!pick(2,0x25c) && people_af_enabled_epoch()==trial);
    int error=test_eyes();
    if (error) return error;
    CHECK(!pick(0,0x257) && people_af_enabled_epoch()!=normal);
    CHECK(!people_af_ridge_eye(6,120,180,118,384,256));
    profiles[0].apply((const u32[]){2},1);
    CHECK(selected_id()==rows[2][6] && people_af_enabled_epoch()!=trial);
    CHECK(!people_af_ridge_eye(6,120,180,118,384,256));
    CHECK(!pick(3,0x257) && saved==3 && status()==0xd2 && selected_id()==rows[3][6]);
    error=test_only();
    if (error) return error;
#ifdef Z72_PEOPLE_SEARCH
    CHECK(rows[4][0]==3003 && rows[4][6]==0x3657);
    for (unsigned l=0;l<3;++l) CHECK(people_menu.label(l,3)[0]);
    CHECK(!pick(4,0x257) && saved==4 && selected_id()==rows[4][6]);
    u32 standalone=people_af_enabled_epoch();
    error=test_search();
    if (error) return error;
    CHECK(rows[5][0]==3004 && rows[5][6]==0x3658);
    for (unsigned l=0;l<3;++l) CHECK(people_menu.label(l,4)[0]);
    CHECK(!pick(5,0x257) && saved==5 && selected_id()==rows[5][6]);
    CHECK((people_af_enabled_epoch()&PEOPLE_MODE_MASK)==PEOPLE_FACE_FALLBACK);
    CHECK(!people_af_ridge_eye(6,120,204,118,384,256));
    error=test_search();
    if (error) return error;
    CHECK(!pick(0,0x257) && !pick(4,0x25c) && people_af_enabled_epoch()!=standalone);
    error=test_luma();
    if (error) return error;
#endif
    CHECK(!pick(1,0x27d) && !people_af_enabled_epoch());
#else
    CHECK(!valid(2) && choice.header[5]==0x20002);
#endif
    return 0;
}

#elif defined(TEST_EYES)
#include "subject_af.h"
#include "subject_af_peer.h"
#define z72_subject_af_tick() 120u
#define z72_subject_af_peer_infer(...) (__builtin_trap(), 0)
#define z72_subject_af_peer_infer_with_data(model,input,roi,epoch,tag,current,hit) \
    ((tag)==PEOPLE_TS_BOX_TAG ? 0 : (__builtin_trap(), 0))
#define z72_people_eye_try(...) (__builtin_trap(), Z72_EYE_CANCELLED)
#include "people_af/people.c"

/* No detail task in this fixture. Both job types use the search lane. */
#define recent search.results[0].value
#define snapshot_state search.state
static unsigned char pixels[FACE_IMAGE_WIDTH*FACE_IMAGE_HEIGHT];

static u32 job[160],kind[]={0,0x200},bad_frame;
static const struct z72_subject_af_roi full={0,0,384,256};
const unsigned char *z72_face_input(u32 job,u32 area,struct z72_subject_af_roi *roi)
{
    (void)job; (void)area;
    *roi=full;
    return bad_frame ? 0 : pixels;
}
void z72_face_write(u32 job,unsigned x,unsigned y,unsigned w,unsigned h)
{
#ifdef Z72_PEOPLE_SEARCH
    if ((people_af_enabled_epoch()&PEOPLE_MODE_MASK)>=PEOPLE_SEARCH) {
        volatile u16 *entry=(volatile u16 *)(job+Z72_FACE_ENTRIES);
        for (unsigned i=0;i<28;++i) entry[i]=0;
        entry[0]=x; entry[1]=y; entry[2]=w; entry[3]=h;
        return;
    }
#endif
    __builtin_trap();
}

int test_boxes(u32 area);
int test_eyes(void)
{
    job[3]=(u32)kind;
    job[7]=FLAG_EYES;
    job[Z72_FACE_COUNT/4]=1;
    volatile u16 *entry=(volatile u16 *)((u32)job+Z72_FACE_ENTRIES);
    entry[0]=192; entry[1]=128; entry[2]=entry[3]=64;
    snapshot_state=SNAPSHOT_BUSY; /* Keep capture() out of the RTOS. */
    for (unsigned i=0;i<sizeof(pixels);++i) pixels[i]=(unsigned char)i;
    recent.sample=(struct people_sample){.box={192,128,64,64,0},.roi=full,.known_x=-1,.known_y=-1,
        .epoch=people_af_enabled_epoch(),.focus=1,.area=6,.tick=100,.is_face=1};
    CHECK(patch(pixels,&recent.sample.box,recent.patch));
    recent.eyes=(struct eye_pair){{{180,118,800},{204,118,800}}};
    recent.sample.generation=1;
    recent.valid=1;
    recent.ridge_mask=3;
    CHECK(!people_af_ridge_eye(6,120,180,118,384,256));
    people_supplement((u32)job,1,6);
    CHECK(ridge_frames==1 && entry[EYE_WORD]==180 && entry[EYE_WORD+EYE_STRIDE]==204);
    CHECK(people_af_ridge_eye(6,280,360,236,768,512));
    CHECK(!people_af_ridge_eye(6,281,180,118,384,256));
    CHECK(!people_af_ridge_eye(4,120,180,118,384,256));
    int error=test_boxes(6);
    if (error) return error;
    people_supplement((u32)job,1,6); /* Two native eyes. */
    CHECK(!people_af_ridge_eye(6,120,180,118,384,256));
    entry[EYE_WORD+EYE_STRIDE+2]=0;
    people_supplement((u32)job,1,6); /* One native eye arrived before apply. */
    CHECK(!has_eye(entry+EYE_WORD+EYE_STRIDE) && ridge_frames==1);
    entry[EYE_WORD+2]=0;
    recent.ridge_mask=0; recent.raw_mask=3;
    people_supplement((u32)job,1,6);
    CHECK(eye_boxes==2 && !people_af_ridge_eye(6,120,180,118,384,256));
    entry[EYE_WORD+2]=entry[EYE_WORD+EYE_STRIDE+2]=0;
    recent.ridge_mask=3; recent.raw_mask=0;
    people_supplement((u32)job,1,6);
    CHECK(people_af_ridge_eye(6,120,180,118,384,256));
    return 0;
}

int test_only(void)
{
    volatile u16 *entry=(volatile u16 *)((u32)job+Z72_FACE_ENTRIES);
    /* The previous hybrid pair must disappear, while the moving face stays. */
    entry[0]=194;
    people_supplement((u32)job,1,4);
    CHECK(ridge_native_skipped==1 && entry[0]==194 && job[Z72_FACE_COUNT/4]==1);
    for (unsigned i=0;i<2*EYE_STRIDE;++i) CHECK(!entry[EYE_WORD+i]);
    recent.sample.epoch=people_af_enabled_epoch();
    recent.sample.area=4;
    entry[EYE_WORD]=60; entry[EYE_WORD+2]=entry[EYE_WORD+3]=10;
    people_supplement((u32)job,1,4);
    CHECK(ridge_native_skipped==2 && entry[EYE_WORD]==182 && entry[EYE_WORD+EYE_STRIDE]==206);
    int error=test_boxes(4);
    if (error) return error;

    /* A zero table rejects this textured crop. Also test no face and tiny
     * input. The peer stub traps if a full-frame search is attempted. */
    struct people_result miss={.sample=recent.sample};
    portrait_refresh(&miss,pixels);
    CHECK(!miss.valid && ridge_time.runs==1);
    miss.sample.is_face=0;
    portrait_refresh(&miss,pixels);
    miss.sample.is_face=1;
    miss.sample.box.width=16;
    portrait_refresh(&miss,pixels);
    CHECK(!miss.valid && !head_runs && !localization.runs);
    recent.valid=0;
    people_supplement((u32)job,1,4);
    CHECK(!has_eye(entry+EYE_WORD) && !has_eye(entry+EYE_WORD+EYE_STRIDE));
    CHECK(!people_af_ridge_eye(4,120,180,118,384,256));
    snapshot_state=SNAPSHOT_IDLE;
    job[Z72_FACE_COUNT/4]=2;
    people_supplement((u32)job,1,4);
    CHECK(!job[Z72_FACE_COUNT/4]);
    people_supplement((u32)job,1,4);
    CHECK(snapshot_state==SNAPSHOT_IDLE);
    return 0;
}

#ifdef Z72_PEOPLE_SEARCH
int test_search(void)
{
    job[7]=FLAG_EYES;
    recent.sample.tick=100;
    for (unsigned i=0;i<sizeof(pixels);++i) pixels[i]=(unsigned char)i;
    volatile u16 *entry=(volatile u16 *)((u32)job+Z72_FACE_ENTRIES);
    snapshot_state=SNAPSHOT_BUSY;
    job[Z72_FACE_COUNT/4]=2;
    bad_frame=1;
    people_supplement((u32)job,1,6);
    CHECK(job[Z72_FACE_COUNT/4]==2);
    bad_frame=0;
    recent.valid=1; /* Stale result from the previous mode. */
    people_supplement((u32)job,1,6);
    CHECK(!job[Z72_FACE_COUNT/4]);
    recent.sample.epoch=people_af_enabled_epoch();
    recent.sample.area=6;
    recent.sample.is_face=0;
    recent.sample.generation=generation;
    recent.ridge_mask=0;
    entry[EYE_WORD+2]=entry[EYE_WORD+3]=10;
    people_supplement((u32)job,1,6); /* No native face. Eye miss keeps the face. */
    CHECK(job[Z72_FACE_COUNT/4]==1 && entry[0]==192 && !has_eye(entry+EYE_WORD));
    CHECK(!people_af_ridge_eye(6,120,180,118,384,256));
    recent.ridge_mask=3;
    job[Z72_FACE_COUNT/4]=2;
    entry[0]=88;
    people_supplement((u32)job,1,6);
    CHECK(job[Z72_FACE_COUNT/4]==1 && entry[0]==192 && entry[EYE_WORD]==180);
    CHECK(people_af_ridge_eye(6,120,180,118,384,256));
    recent.ridge_mask=2;
    people_supplement((u32)job,1,6);
    CHECK(!has_eye(entry+EYE_WORD) && has_eye(entry+EYE_WORD+EYE_STRIDE));
    CHECK(!people_af_ridge_eye(6,120,180,118,384,256));
    CHECK(people_af_ridge_eye(6,120,204,118,384,256));
    job[7]=0;
    people_supplement((u32)job,1,6);
    CHECK(job[Z72_FACE_COUNT/4]==1 && !has_eye(entry+EYE_WORD));
    CHECK(!people_af_ridge_eye(6,120,180,118,384,256));
    CHECK(!people_af_ridge_eye(6,120,204,118,384,256));
    recent.sample.tick=120u-MAX_AGE_MS-1u;
    people_supplement((u32)job,1,6);
    CHECK(!job[Z72_FACE_COUNT/4]);
    for (unsigned i=0;i<sizeof(pixels);++i) pixels[i]=0;
    struct people_result blank={.sample=recent.sample};
    blank.sample.tick=120;
    portrait_refresh(&blank,pixels);
    unsigned fallback=(blank.sample.epoch&PEOPLE_MODE_MASK)==PEOPLE_FACE_FALLBACK;
    CHECK(!blank.valid && head_runs==fallback && !localization.runs && scan_time.runs==1+fallback);
    CHECK(fallback_runs==fallback && !fallback_boxes && !fallback_tracks);
    return 0;
}
#endif

#elif defined(TEST_LUMA)
#include "histogram_horizon/waveform.c"

static u32 values[4],fields;
void z72_diagnostics_u32(struct z72_diagnostic_log *log,const char *key,u32 value)
{
    (void)log;
    (void)key;
    if (fields<4) values[fields]=value;
    ++fields;
}

int test_luma(void)
{
    /* Synthetic dimensions. Neither output's canvas size is a measurement. */
    CHECK(!lcd_size && !evf_size);
    const u32 plane=0x48000000u;
    WORD(PAGE_TABLE+4*(plane>>20))=plane|0x14422u;
    for (unsigned i=0;i<2;++i) {
        u32 output=i ? Z72_EVF_OUTPUT : Z72_LCD_OUTPUT;
        u32 f=(i ? 0xb1d6ad3cu : 0xb1d697dcu)+0xf8u;
        WORD(f)=1;
        HALF(f+4)=2;
        HALF(f+6)=HALF(f+0xa)=1024;
        HALF(f+0xc)=640;
        HALF(f+0xe)=720+160*i;
        HALF(f+0x10)=480+80*i;
        HALF(f+0x12)=12;
        HALF(f+0x14)=16;
        WORD(f+0x18)=plane;
        WORD(f+0x1c)=plane+1024*640;
        WORD(f+0x84)=0x102637c3u;
        sample_frame(f,output,i ? 0 : Z72_LCD_LEFT,WAVEFORM_PHOTO,100);
        HALF(f+0xe)=384;
        sample_frame(f,output,0,WAVEFORM_MOVIE,200);
        HALF(f+0x12)=900; /* Visible region extends beyond pitch. */
        sample_frame(f,output,0,WAVEFORM_PHOTO,300);
        HALF(f+0x12)=0;
        WORD(f+0x84)=0;
        sample_frame(f,output,0,WAVEFORM_PHOTO,400);
    }
    waveform_photo_luma.collect(0);
    CHECK(fields==4 && values[0]==720 && values[1]==480 && values[2]==880 && values[3]==560);
    return 0;
}

#elif defined(TEST_BOXES)
#include "subject_boxes/display.c"
int subject_boxes_switch_enabled(void) { return 0; }
int movie_boxes_switch(void) { return 0; }

int test_boxes(u32 area)
{
    struct rectangle stock={100,90,20,20,7,0,0},out[DRAW_COUNT];
    struct corners clip={0,0,720,480};
    tick_live=120; palette_live=0x0301;
    display_frame.mode=area|(1<<3);
    display_frame.width=768; display_frame.height=512;
    display_frame.eye=1; display_frame.count=1;
    struct subject *s=&display_frame.subjects[0];
    s->eye[0]=(struct region){360,236,20,20};
    s->eye[1]=(struct region){408,236,20,20};
    CHECK(build_boxes(out,stock,0,&clip,&clip,0,0)==3);
    CHECK(out[1].x==104 && out[1].y==83 && out[1].w==12 && out[1].h==4 && out[1].color==3);
    CHECK(out[2].x==stock.x && out[2].color==stock.color);
    int16_t packet[100]={0};
    display_frame.eye=0;
    packet[96]=packet[98]=384; packet[97]=packet[99]=256; /* Head centre. */
    CHECK(build_boxes(out,stock,(const byte *)packet,&clip,&clip,0,0)==2);
    packet[96]=packet[98]=408; packet[97]=packet[99]=236; /* Second eye. */
    CHECK(build_boxes(out,stock,(const byte *)packet,&clip,&clip,0,0)==3);
    display_frame.eye=1;
    stock.y=1;
    CHECK(build_boxes(out,stock,0,&clip,&clip,0,0)==3 && out[1].y==24);
    stock.y=90; clip.bottom=112; clip.top=90;
    CHECK(build_boxes(out,stock,0,&clip,&clip,0,0)==2);
    clip.top=0; clip.bottom=480;
    s->eye[0].x+=10;
    CHECK(build_boxes(out,stock,0,&clip,&clip,0,0)==2);
    s->eye[0].x-=10;
    display_frame.mode=area|(1<<3)|MOVIE;
    CHECK(build_boxes(out,stock,0,&clip,&clip,0,0)==2);
    display_frame.mode=area|(2<<3);
    CHECK(build_boxes(out,stock,0,&clip,&clip,0,0)==2);
    display_frame.mode=area|(1<<3);
    display_frame.count=NATIVE_COUNT;
    for (unsigned i=1;i<NATIVE_COUNT;++i)
        display_frame.subjects[i].parent=(struct region){370,246,18,18};
    CHECK(build_boxes(out,stock,0,&clip,&clip,0,0)==DRAW_COUNT);
    CHECK(out[DRAW_COUNT-1].color==stock.color && out[DRAW_COUNT-2].h!=4);
    return 0;
}
#endif
