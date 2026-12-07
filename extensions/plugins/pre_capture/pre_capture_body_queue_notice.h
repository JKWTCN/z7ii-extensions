/* SPDX-License-Identifier: MIT */
static z72_u32 body_queue_find(z72_u32 id)
{
    for (z72_u32 i=0;i<CARD_RECORDS && id;++i) {
        z72_u32 current=LOAD(card_jobs[i][3]);
        if (current==id && LOAD(card_jobs[i][4])) return i;
        if (!current) break;
    }
    return CARD_RECORDS;
}

static z72_u32 body_queue_notice(z72_u32 event,z72_u32 request,int *play_sound)
{
    if (!LOAD(in_flight) || LOAD(file_done) ||
        !pre_capture_ram(request,0x4bdc)) return 0;
    z72_u32 owner=WORD(request+0xc),context=pre_capture_ram(owner,0x4f8) ? WORD(owner+0x4f4) : 0;
    if (!pre_capture_ram(context,0x3400) || BYTE(context+0x27fa) || BYTE(context+0xe7)) return 0;
    z72_u32 count=WORD(request+0x7c);
    if (event==0x041b0031u && count<4) {
        z72_u32 n=count+1,id=WORD(request+n*0xb8+0x20),slot=body_queue_find(id);
        if (slot==CARD_RECORDS || LOAD(card_routes[slot])!=1 ||
            card_jobs[slot][0]!=request || card_jobs[slot][1]!=owner ||
            card_jobs[slot][2]!=context || WORD(owner+0x41c+4*n)) return 0;
        z72_u32 ready=1;
        if (!__atomic_compare_exchange_n(&card_jobs[slot][4],&ready,2,0,
                __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
        return (BYTE(request+n*0xb8+0x7c) || WORD(request+4)) ? 4 : 1;
    }
    if (WORD(request+4) || (event!=0x041b0030u && event!=0x041b0090u && event!=0x041b0095u))
        return 0;
    z72_u32 ids[4],files=0,route=body_queue_ids((const volatile z72_u32 *)(owner+0x10),ids,&files);
    if (!route || (event==0x041b0030u && (!count || count>files || WORD(request+0x360))))
        return 0;
    for (z72_u32 i=0;i<files;++i)
        if (!CALL(0x105094e5u,z72_u32,z72_u32)(ids[i])) return 0;
    z72_u32 first=body_queue_find(ids[0]),observed=tick(),snapshot=LOAD(control);
    if (first<CARD_RECORDS) {
        observed=card_queue_frames[first].tick;
        snapshot=card_queue_frames[first].control;
    }
    if (route!=body_card_route) STORE(gate_fault,1);
    for (z72_u32 i=0;i<files;++i) {
        z72_u32 slot=track_card(request,owner,context,ids[i],ids[0],observed,snapshot);
        if (slot==CARD_RECORDS) return 0;
        if (event!=0x041b0030u) {
            z72_u32 empty=0;
            __atomic_compare_exchange_n(&card_routes[slot],&empty,2,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
        } else if (WORD(request+count*0xb8+0x20)==ids[i] && LOAD(card_jobs[slot][4])==1) {
            card_jobs[slot][0]=request; card_jobs[slot][1]=owner; card_jobs[slot][2]=context;
            STORE(card_routes[slot],1);
        }
    }
    /* First record owns the group counters and sound notice even if callbacks repeat. */
    first=body_queue_find(ids[0]);
    z72_u32 empty=0;
    if (first<CARD_RECORDS && __atomic_compare_exchange_n(&card_queue_frames[first].cached,&empty,files,0,
            __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        *play_sound=(card_queue_frames[first].control&FROZEN)!=0;
        __atomic_fetch_add(&body_card_expected,files,__ATOMIC_ACQ_REL);
        __atomic_fetch_add(&body_card_groups,1,__ATOMIC_ACQ_REL);
    }
    return 0;
}
