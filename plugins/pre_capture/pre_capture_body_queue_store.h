/* SPDX-License-Identifier: MIT */
/* A backup exposure uses one cache slot per format and up to two stock IDs. */
static z72_u32 body_pre_jobs[RING_SLOTS][2];

static void body_queue_reserve(void)
{
    z72_u32 first_post[2]={0xffffffffu,0xffffffffu},expected=0;
    for (z72_u32 route=body_card_route;route;route>>=3) expected|=1u<<((route&7u)-1);
    for (z72_u32 i=0;i<CARD_RECORDS && card_jobs[i][3];++i)
        if (card_queue_frames[i].control&FROZEN) {
            z72_u32 id=card_jobs[i][3],stem=id&0x1fffffe0u,media=id>>29;
            if (stem<first_post[media]) first_post[media]=stem;
        }
    for (z72_u32 slot=0;slot<RING_SLOTS;++slot) {
        body_pre_jobs[slot][0]=body_pre_jobs[slot][1]=0;
        if (ring[slot].state!=2 || !ring_card_job[slot]) continue;
        z72_u32 group=card_queue_frames[ring_card_job[slot]-1].group,seen=0;
        for (z72_u32 i=0;i<CARD_RECORDS && card_jobs[i][3];++i) {
            if (card_queue_frames[i].group!=group || LOAD(card_queue_frames[i].discard)!=1 ||
                LOAD(card_jobs[i][4])!=2) continue;
            z72_u32 id=card_jobs[i][3],media=id>>29,type=id&15u;
            if ((id&0x1fffffe0u)>=first_post[media]) continue;
            seen|=1u<<(2*media+type);
            if (type==quality_type[slot]) body_pre_jobs[slot][media]=i+1;
        }
        if (seen!=expected || !quality_complete[slot] ||
            (!body_pre_jobs[slot][0] && !body_pre_jobs[slot][1])) {
            ring_release(slot);
            continue;
        }
        z72_u32 at=store_plan[1];
        while (at) {
            z72_u32 prev=store_order[at-1],delta=ring[slot].order-ring[prev].order;
            if (delta ? delta<0x80000000u : quality_type[slot]>=quality_type[prev]) break;
            store_order[at--]=prev;
        }
        store_order[at]=slot;
        ++store_plan[1];
    }
}

static z72_u32 body_queue_save(z72_u32 slot)
{
    for (z72_u32 media=0;media<2;++media) {
        z72_u32 job=body_pre_jobs[slot][media];
        if (!job) continue;
        --job;
        STORE(card_queue_frames[job].discard,0); /* The ID may now be opened. */
        z72_u32 result=store_native(slot,card_jobs[job][3]);
        if (result) return result;
    }
    return 0;
}

static z72_u32 body_queue_saved_groups(void)
{
    z72_u32 saved=0;
    for (z72_u32 i=0;i<CARD_RECORDS && card_jobs[i][3];++i) {
        if (!(card_queue_frames[i].control&FROZEN) || !card_queue_frames[i].cached) continue;
        z72_u32 closed=0,group=card_queue_frames[i].group;
        for (z72_u32 j=i;j<CARD_RECORDS && card_jobs[j][3];++j)
            if (card_queue_frames[j].group==group && LOAD(card_image_seen[j])) ++closed;
        if (closed==card_queue_frames[i].cached) ++saved;
    }
    return saved;
}
