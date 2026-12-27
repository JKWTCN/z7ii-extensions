/* SPDX-License-Identifier: MIT */
/* Link the real main and companion inference code into one Thumb fixture.
 * Replace the RTOS transport with a synchronous, tagged request. */
#include "subject_af_peer.h"

#ifdef Z72_SUBJECT_AF_SLAVE
#include "slave.c"

static struct z72_subject_af_peer_request request;
const struct z72_subject_af_peer_request *z72_subject_af_request(void) { return &request; }

int peer_probe(const unsigned char *pixels,const struct z72_subject_af_roi *roi,
               unsigned tag,struct z72_subject_af_hit *hit)
{
    request.model=Z72_SUBJECT_AF_PEOPLE;
    request.source_tick=tag;
    people_rows.id=-1; /* Execute both halves serially. */
    return z72_people_af_infer(pixels,roi,hit);
}
#else
#include "subject_af.h"
static unsigned now;
#define z72_subject_af_tick() now
#define z72_people_eye_try(...) (__builtin_trap(), Z72_EYE_CANCELLED)
#include "people.c"

int peer_probe(const unsigned char *,const struct z72_subject_af_roi *,unsigned,struct z72_subject_af_hit *);
enum route { PEER, LOCAL, BAD_REPLY, LATE };
static unsigned route;
static struct z72_subject_af_work reply;
static unsigned requests;

u32 people_af_enabled_epoch(void) { return search.snapshot.epoch; }
u32 z72_face_area(u32 focus,unsigned subject) { (void)focus; (void)subject; return 6; }
void z72_subject_af_report_work(const struct z72_subject_af_work *work) { reply=*work; }
const struct z72_subject_af_work *z72_subject_af_people_work(void) { return &reply; }

int z72_subject_af_peer_infer_with_data(enum z72_subject_af_model model,const unsigned char *frame,
    const struct z72_subject_af_roi *roi,u32 epoch,u32 tag,int (*valid)(u32),struct z72_subject_af_hit *hit)
{
    if (model!=Z72_SUBJECT_AF_PEOPLE || !valid(epoch)) __builtin_trap();
    if ((epoch&PEOPLE_MODE_MASK)==PEOPLE_FACE_FALLBACK && tag!=PEOPLE_TS_BOX_TAG) __builtin_trap();
    ++requests;
    if (route==LOCAL) return -1;
    int found=peer_probe(frame,roi,tag,hit);
    if (found && tag==PEOPLE_TS_BOX_TAG &&
        (reply.tag!=tag || reply.rows || reply.assisted || reply.target)) __builtin_trap();
    if (route==BAD_REPLY) reply.tag=PEOPLE_TS_TAG;
    if (route==LATE) now+=MAX_AGE_MS+1;
    return found;
}

unsigned char pixels[384*256];
struct people_result answer;
void probe(const int *args,int *out)
{
    route=args[0];
    now=args[1];
    requests=0;
    search.snapshot=(struct people_sample){.epoch=args[2],.tick=now,.roi={0,0,384,256},
        .focus=1,.area=6,.known_x=-1,.known_y=-1,.want_eyes=args[3]};
    answer.sample=search.snapshot;
    u32 tracks=fallback_tracks;
    portrait_refresh(&answer,pixels);
    if (localization.runs || ((args[2]&PEOPLE_MODE_MASK)==PEOPLE_FACE_FALLBACK && answer.raw_mask))
        __builtin_trap();
    out[0]=answer.valid ? (int)(answer.ridge_mask|answer.raw_mask) : -1;
    out[1]=requests;
    out[2]=tracks!=fallback_tracks;
    const struct face_hit *box=&answer.sample.box;
    out[3]=box->x; out[4]=box->y; out[5]=box->width; out[6]=box->height;
    for (int i=0;i<2;++i) {
        out[7+2*i]=answer.eyes.p[i].x;
        out[8+2*i]=answer.eyes.p[i].y;
    }
}
#endif
