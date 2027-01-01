/* SPDX-License-Identifier: MIT */
/* Observe the real SDK input listener; never consume native count/end events. */
static void stream_event(z72_u32 event,z72_u32 argument)
{
    z72_u32 state=LOAD(stream.phase);
    z72_u32 active=state==1 || state==2;
    if (state==3 && event==0x04100074u)
        __atomic_fetch_or(&stream.fault,0x80,__ATOMIC_RELAXED);
    if (active && event==0x04100074u) {
        if (!pre_capture_ram(argument,4) || !WORD(argument) || WORD(argument)>0xffffffffu-LOAD(stream.units))
            __atomic_fetch_or(&stream.fault,1,__ATOMIC_RELAXED);
        else __atomic_fetch_add(&stream.units,WORD(argument),__ATOMIC_RELEASE);
        STORE(stream.progress,tick());
    }
    /* The original terminal handler resets its accounting. Retain the actual
     * count before forwarding, then require its genuine SDK busy retirement. */
    z72_u32 final=active && event==0x04100075u ? WORD(0xb18693a4u) : 0;
    CALL(STREAM_NATIVE,void,z72_u32,z72_u32)(event,argument);
    if (active && event==0x04100075u && !BYTE(0xb1869364u) && !BYTE(0xb1869365u) && !BYTE(0xb186936bu)) {
        if (final!=LOAD(stream.units)) __atomic_fetch_or(&stream.fault,4,__ATOMIC_RELAXED);
        STORE(stream.expected,final);
        STORE(stream.end_tick,tick()); STORE(stream.phase,3);
        wake_worker();
    }
}

static z72_u32 stream_expired(z72_u32 now,z72_u32 stamp)
{
    /* Another task may publish a tick newer than the worker's entry sample. */
    z72_u32 elapsed=now-stamp;
    return elapsed>=20000u && elapsed<0x80000000u;
}

static z72_u32 card_stream_drain(z72_u32 now)
{
    z72_u32 phase=LOAD(stream.phase);
    if (phase==1) {
        z72_u32 reason=0;
        if (LOAD(control)&FROZEN) {
            if (!continue_held() && (LOAD(card_queue_post_seen) || now-LOAD(trigger_tick)>=2000u)) reason|=1;
        } else if (!LOAD(half) || !LOAD(half_latch)) reason|=1;
        /* Reserve room for terminal outputs already admitted by the SDK. */
        z72_u32 limit=CARD_RECORDS-32u*body_card_files,units=LOAD(stream.units);
        if (units>=CARD_RECORDS || units*body_card_files>=limit || LOAD(card_tracked)>=limit) reason|=2;
        if (io_result || LOAD(stream.fault) || LOAD(gate_fault)) reason|=4;
        if (!LOAD(enabled) || LOAD(enable_request)==1 || (view_blockers()&0x1cu) ||
            capture_blocked() || stream_expired(now,LOAD(stream.progress))) reason|=8;
        if (reason) {
            card_queue_cancel_review();
            /* A full edge can freeze the live generation as we check SW1.
             * Let that edge win over a stop requested solely by SW1 up. */
            if (reason==1 && (LOAD(control)&FROZEN) &&
                (continue_held() || (!LOAD(card_queue_post_seen) && now-LOAD(trigger_tick)<2000u))) return 0;
            z72_u32 running=1;
            if (!__atomic_compare_exchange_n(&stream.phase,&running,2,0,
                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
            STORE(stream.stop_tick,now);
            if ((LOAD(control)&(CANCELLED_GENERATION|FROZEN))==CANCELLED_GENERATION) {
                /* 103ec48a latches the review preference in the active capture
                 * context. 103e686a reads it on the automatic review path. */
                z72_u32 state=BYTE(CAPTURE_CONTEXT);
                z72_u32 review=LOAD(WORD(CAPTURE_IMAGE_REVIEW));
                z72_u32 cleared=state==1 && review==1;
                if (cleared) STORE(WORD(CAPTURE_IMAGE_REVIEW),0);
            }
            z72_u32 mode=0;
            if (CALL(0x103bac41u,z72_u32,const z72_u32 *)(&mode))
                __atomic_fetch_or(&stream.fault,8,__ATOMIC_RELAXED);

        }
        return 0;
    }
    if (phase==3 && !(LOAD(stream.fault)&0x84u) && !LOAD(card_peer_inflight) &&
        !LOAD(peer_active) && !LOAD(ring_busy) &&
        !card_native_busy() && !WORD(FILE_STATE+0x2c) &&
        LOAD(body_card_groups)==LOAD(stream.expected) && LOAD(card_tracked)==LOAD(body_card_expected) &&
        LOAD(card_finished)==LOAD(body_card_expected) &&
        LOAD(card_image_next)==LOAD(card_image_count) &&
        (io_result || LOAD(card_image_count)
        +LOAD(card_queue_pre_done)
        ==
        LOAD(body_card_expected)
        )) {
        if (LOAD(stream.fault)) STORE(enabled,0);
        return 1;
    }
    if ((phase==2 || phase==3) && !(LOAD(stream.fault)&0x20u) &&
        stream_expired(now,phase==2 ? LOAD(stream.stop_tick) : LOAD(stream.end_tick))) {
        /* Missing native completions are not proof that it is safe to release
         * the destination or accept a new session. */
        STORE(enabled,0);
        __atomic_fetch_or(&stream.fault,0x20,__ATOMIC_RELAXED);

    }
    if (!phase && !LOAD(card_peer_inflight) && !LOAD(peer_active) &&
        !LOAD(ring_busy) && !card_native_busy() && !WORD(FILE_STATE+0x2c)) {
        if (!io_result) io_result=3;
        STORE(enabled,0);
        return 1;
    }
    return 0;
}
