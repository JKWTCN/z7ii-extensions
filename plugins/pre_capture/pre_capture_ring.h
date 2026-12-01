/* SPDX-License-Identifier: MIT */
/* C 1.70 JPEG components -> separately owned native pool allocations.
 * Included only by the independent multi-frame experiment. No borrowed image
 * pointer survives its native output callback / slave acknowledgement.
 */
#define RING_SLOTS 12u
#define RING_BYTES (128u*1024u*1024u)
#define RAW_WORK_BYTES 0x056ac000u
#define RAW_POOL_UNIT 0x34c800u
#define RAW_POOL_CONFIG (0xb1d6b6acu+0xfu*0x2f70u)
#define POOL_CALLBACK 0xb18108ccu
#define RAW_CACHE_PARTS 40u
#define RING_FULL_BYTES (Z72_PRE_SEQUENCE ? 192u*1024u*1024u : RING_BYTES)
#define BURST_FRAMES 8u
#define BATCH_JOBS 16u
struct cached_jpeg {
    z72_u32 lease,address,capacity,size,ready_tick,generation,order,state;
};
struct capture_job {
    z72_u32 request,token,slot,context,order,claimed;
    z72_u32 observed_tick,observed_control;
};
static struct cached_jpeg ring[RING_SLOTS];
struct raw_cache_part { z72_u32 lease,address,capacity; };
static struct raw_cache_part raw_parts[RING_SLOTS][RAW_CACHE_PARTS];
static z72_u32 raw_part_count[RING_SLOTS];
/* Job index plus one, zero after a save attempt. Protected by ring_busy. */
static z72_u32 ring_card_job[RING_SLOTS];
static struct capture_job jobs[BATCH_JOBS];
static z72_u32 quality_type[RING_SLOTS],quality_complete[RING_SLOTS];
static z72_u32 quality_expected[BATCH_JOBS],quality_received[BATCH_JOBS];
static z72_u32 quality_stem[BATCH_JOBS],quality_result[BATCH_JOBS];
static volatile z72_u32 ring_busy,ring_count,ring_bytes,ring_peak,ring_drops;
static volatile z72_u32 batch_expected,batch_seen,batch_created,job_sequence;
static z72_u32 batch_calls,pool_failures,copy_failures,map_failures,cache_saves;
static z72_u32 expired_frames,busy_drops,last_copy_ms,max_copy_ms,window_limited;
static z72_u32 duration_index=1;
static z72_u32 choice_time,save_failures,quarantined_bytes;
static volatile z72_u32 pre_failed;
static const z72_u32 durations[]={300,500,700,1000};
static const char *const duration_labels[]={"0.3 s","0.5 s","0.7 s","1 s"};
static const char *const time_labels[]={"Pre-capture time: 0.3 s","Pre-capture time: 0.5 s",
    "Pre-capture time: 0.7 s","Pre-capture time: 1 s"};
static _Alignas(64) unsigned char ring_zeros[512],ring_signature[64];

/* These compare/exchanges are also used by the file task, peer receiver and
 * worker. Never spin on another task: a competing output is discarded with a
 * normal reply, not allowed to stall the native encoder or an input callback.
 */
static z72_u32 ring_enter(void)
{
    z72_u32 empty=0;
    return __atomic_compare_exchange_n(&ring_busy,&empty,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static void ring_leave(void) { STORE(ring_busy,0); }
static void ring_free_storage(z72_u32 i,z72_u32 lease)
{
    CALL(0x10298c61u,z72_u32,z72_u32,z72_u32)(lease,0xf);
    for (z72_u32 j=1;j<raw_part_count[i];++j)
        CALL(0x10298c61u,z72_u32,z72_u32,z72_u32)(raw_parts[i][j].lease,0xf);
    raw_part_count[i]=0;
}
static void ring_release_one(z72_u32 i)
{
    struct cached_jpeg *f=&ring[i];
    if (!f->lease || f->state==3 || (Z72_PRE_PROMOTE && f->state==4)) return;
    ring_card_job[i]=0;
    /* A failed DMA is quarantined; a live writer owns state4 until close. */
    ring_free_storage(i,f->lease);
    ring_bytes-=f->capacity;
    if (f->state==2) --ring_count;
    for (z72_u32 j=0;j<sizeof(*f)/4;++j) ((volatile z72_u32 *)f)[j]=0;
    quality_type[i]=quality_complete[i]=0;
}
static void ring_release(z72_u32 i)
{
    z72_u32 order=ring[i].order;
    if (!order && !Z72_PRE_BODY_QUEUE) { ring_release_one(i); return; }
    for (z72_u32 j=0;j<RING_SLOTS;++j)
        if (ring[j].order==order && (!Z72_PRE_BODY_QUEUE || ring[j].state==2)) ring_release_one(j);
}
static void ring_expire(z72_u32 now,z72_u32 generation)
{
    for (z72_u32 i=0;i<RING_SLOTS;++i) if (ring[i].state==2 &&
        (ring[i].generation!=generation || now-ring[i].ready_tick>durations[duration_index])) {
        ring_release(i); ++expired_frames;
    }
}
static void ring_maintain(void)
{
    if (!LOAD(enabled) || LOAD(fallback[3]) || LOAD(cycle_done) || !ring_enter()) return;
    /* Sample time under the copy lock, before observing freeze. Newer JPEGs
     * cannot have a future ready_tick; a full press after this sample can only
     * advance the cutoff. Already frozen frames keep their trigger window.
     * Never wait for the next JPEG to return expired pool leases.
     */
    z72_u32 now=tick(),current=LOAD(control);
    if (!(current&FROZEN)) ring_expire(now,current&~7u);
    ring_leave();
}
static z72_u32 ring_node_fits(z72_u32 node,z72_u32 bytes,z72_u32 budget)
{
    if (!pre_capture_ram(node,12)) return 0;
    z72_u32 address=WORD(node),capacity=WORD(node+4);
    return address && capacity>=bytes && capacity<=budget && address<=0xffffffffu-capacity;
}
static z72_u32 body_pool_fit(z72_u32 bytes)
{
    return CALL(0x10298cbdu,z72_u32,z72_u32,z72_u32)(0xf,bytes);
}

static z72_u32 body_pool_take(struct cached_jpeg *owner,z72_u32 bytes,z72_u32 budget)
{
    z72_u32 node=CALL(0x10297d23u,z72_u32,z72_u32,z72_u32)(RAW_POOL_CONFIG,bytes);
    if (!node) return 0;
    z72_u32 lease=pre_capture_ram(node,12) ? WORD(node+8) : 0;
    if (!pre_capture_ram(lease,8) || !ring_node_fits(node,bytes,budget)) {
        CALL(0x10297d2fu,void,z72_u32,z72_u32)(RAW_POOL_CONFIG,node);
        return 0;
    }
    WORD(lease)=(z72_u32)owner; WORD(lease+4)=node;
    return lease;
}

static void body_pool_return(z72_u32 lease)
{
    CALL(0x10298f79u,void,z72_u32,z72_u32)(lease,0xf);
}

static z72_u32 body_pool_split(z72_u32 slot,z72_u32 bytes,z72_u32 budget)
{
    /* Keep one stock RAW work extent off the free lists until all cache
     * pieces are reserved. The caller holds the native lock throughout. */
    z72_u32 work=body_pool_take(&ring[slot],RAW_WORK_BYTES,RAW_WORK_BYTES+RAW_POOL_UNIT-1);
    if (!work) return 0;
    z72_u32 needed=(bytes+RAW_POOL_UNIT-1)/RAW_POOL_UNIT;
    z72_u32 available=body_pool_fit(RAW_POOL_UNIT),count=0;
    if (available>=needed && needed<=budget/RAW_POOL_UNIT && needed<=RAW_CACHE_PARTS) {
        while (needed && count<RAW_CACHE_PARTS) {
            z72_u32 low=0,high=needed;
            while (low<high) {
                z72_u32 mid=low+(high-low+1)/2;
                if (body_pool_fit(mid*RAW_POOL_UNIT)) low=mid;
                else high=mid-1;
            }
            if (!low) break;
            z72_u32 lease=body_pool_take(&ring[slot],low*RAW_POOL_UNIT,low*RAW_POOL_UNIT);
            if (!lease) break;
            z72_u32 node=WORD(lease+4);
            raw_parts[slot][count++]=(struct raw_cache_part){lease,WORD(node),WORD(node+4)};
            needed-=low;
        }
    }
    body_pool_return(work);
    if (needed || !body_pool_fit(RAW_WORK_BYTES)) {
        while (count) body_pool_return(raw_parts[slot][--count].lease);
        return 0;
    }
    raw_part_count[slot]=count;
    return raw_parts[slot][0].lease;
}

static z72_u32 body_pool_reserve(z72_u32 slot,z72_u32 bytes,z72_u32 budget,z72_u32 mode)
{
    /* 10298BEA takes the pool lock before calling the variable allocator.
     * Use its lock and unlocked query here so the trial is invisible to
     * other pool users until there is a full RAW work extent left. */
    if (WORD(POOL_CALLBACK+4) || !CALL(0x10298f65u,z72_u32,z72_u32)(0xf)) return 0;
    z72_u32 lease=0,unit=WORD(RAW_POOL_CONFIG+8);
    if (unit && unit<=0xffffffffu-bytes-RAW_WORK_BYTES &&
        BYTE(RAW_POOL_CONFIG+0xd) && BYTE(RAW_POOL_CONFIG+0x2f28)) {
        z72_u32 work=body_pool_fit(RAW_WORK_BYTES);
        if (work) {
            lease=body_pool_take(&ring[slot],bytes,budget);
            if (lease && !body_pool_fit(RAW_WORK_BYTES)) {
                body_pool_return(lease);
                lease=0;
            }
            if (!lease && mode==1 && unit==RAW_POOL_UNIT) lease=body_pool_split(slot,bytes,budget);
        }
    }
    CALL(0x10298f51u,void,z72_u32)(0xf);
    /* Same allocator notification and lifetime as the normal lease path. */
    z72_u32 notify=WORD(POOL_CALLBACK);
    if (lease && notify) {
        z72_u32 count=raw_part_count[slot] ? raw_part_count[slot] : 1;
        for (z72_u32 i=0;i<count;++i) CALL(notify,void,z72_u32,z72_u32)(0x43020001u,0x4000fu);
    }
    return lease;
}
static z72_u32 ring_reserve(z72_u32 bytes
    ,z72_u32 order,z72_u32 mode
)
{
    z72_u32 slot=RING_SLOTS,budget=RING_BYTES,lease=0;
    z72_u32 variable_raw=(quality_mask&2u) && BYTE(RAW_POOL_CONFIG+0xd);
    for (z72_u32 tries=0;tries<=RING_SLOTS;++tries) {
        slot=RING_SLOTS;
        for (z72_u32 i=0;i<RING_SLOTS;++i) if (!ring[i].lease) { slot=i; break; }
        /* Locked native availability query. Leave capacity for at least two
         * further chunks of this size; allocation may still legitimately fail.
         * Never write a pool limit, busy mask or a private pixel address.
         */
        budget=RING_BYTES;
        z72_u32 needed=bytes;
        z72_u32 budget_ok=needed<=budget && slot<RING_SLOTS && ring_bytes<=budget-needed;
        if (budget_ok) {
            if (variable_raw) {
                lease=body_pool_reserve(slot,bytes,budget-ring_bytes,mode);
                if (lease) break;
            } else if (quality_mask&2u) {
                z72_u32 capacity=WORD(RAW_POOL_CONFIG+8);
                if (capacity>=RAW_WORK_BYTES && capacity>=bytes &&
                    CALL(0x10298d15u,z72_u32,z72_u32,z72_u32)(0xf,RAW_WORK_BYTES)>=2) break;
            } else
            if (CALL(0x10298d15u,z72_u32,z72_u32,z72_u32)(0xf,bytes)>=3) break;
        }
        z72_u32 old=RING_SLOTS;
        for (z72_u32 i=0;i<RING_SLOTS;++i)
            if (ring[i].state==2 && ring[i].order!=order &&
                (!(quality_mask&2u) || !quality_complete[i]) &&
                (old==RING_SLOTS || ring[i].order<ring[old].order)) old=i;
        if (old==RING_SLOTS || (LOAD(control)&FROZEN)) {
            ++pool_failures;
            return RING_SLOTS;
        }
        ring_release(old); ++ring_drops; ++window_limited;
    }
    if (slot==RING_SLOTS) return RING_SLOTS;
    struct cached_jpeg *f=&ring[slot];
    if (!variable_raw)
        lease=CALL(0x10298bebu,z72_u32,z72_u32,z72_u32,z72_u32)((z72_u32)f,0xf,bytes);
    if (!lease) { ++pool_failures; return RING_SLOTS; }
    z72_u32 node=pre_capture_ram(lease,8) ? WORD(lease+4) : 0;
    z72_u32 first_bytes=bytes;
    if (raw_part_count[slot]) first_bytes=raw_parts[slot][0].capacity;
    if (!ring_node_fits(node,first_bytes,budget-ring_bytes) || WORD(node+8)!=lease
        || (!variable_raw && (quality_mask&2u) && !CALL(0x10298d15u,z72_u32,z72_u32,z72_u32)(0xf,RAW_WORK_BYTES))
        ) {
        /* The acquired descriptor is owned even on an unexpected layout. Use
         * its native destructor; never attempt to interpret/free pixel memory.
         */
        ring_free_storage(slot,lease);
        ++pool_failures; return RING_SLOTS;
    }
    f->lease=lease; f->address=WORD(node); f->capacity=WORD(node+4); f->state=1;
    for (z72_u32 j=1;j<raw_part_count[slot];++j) f->capacity+=raw_parts[slot][j].capacity;
    ring_bytes+=f->capacity;
    if (ring_bytes>ring_peak) ring_peak=ring_bytes;
    return slot;
}

/* Same DMA wrapper and foreign mapping as the P: writer (105bf0da), with
 * checked return values. Serialize the mapping until DMA completes, using the
 * original FS mapping mutex. A peer address is never read with the master CPU.
 */
static z72_u32 ring_copy_bytes(z72_u32 dest,z72_u32 source,z72_u32 bytes,z72_u32 foreign)
{
    if (!bytes) return 0;
    CALL(0x103d5919u,void,z72_u32)(0xb1808a78u);
    z72_u32 mapped=foreign ? CALL(0x1038848bu,z72_u32,z72_u32,z72_u32,z72_u32)(3,source,bytes) : source;
    z72_u32 result=3;
    if (mapped==0xffffffffu) ++map_failures;
    else result=CALL(0x105bc399u,z72_u32,z72_u32,z72_u32,z72_u32)(dest,mapped,bytes);
    CALL(0x103d58fbu,void,z72_u32)(0xb1808a78u);
    return result;
}
static z72_u32 ring_copy_span(z72_u32 slot,z72_u32 offset,z72_u32 source,z72_u32 bytes,z72_u32 foreign)
{
    if (raw_part_count[slot]) {
        for (z72_u32 i=0;i<raw_part_count[slot];++i) {
            const struct raw_cache_part *part=&raw_parts[slot][i];
            if (offset>=part->capacity) { offset-=part->capacity; continue; }
            z72_u32 count=part->capacity-offset;
            if (count>bytes) count=bytes;
            z72_u32 result=ring_copy_bytes(part->address+offset,source,count,foreign);
            if (result || count==bytes) return result;
            bytes-=count; source+=count; offset=0;
        }
        return 3;
    }
    return ring_copy_bytes(ring[slot].address+offset,source,bytes,foreign);
}
static z72_u32 ring_copy_jpeg(z72_u32 record,z72_u32 mode,const struct capture_job *job)
{
    z72_u32 source_tick=tick(),current=LOAD(control);
    z72_u32 observed=job->observed_tick,order=job->order;
    if (!LOAD(enabled) || (!(current&FROZEN) && !LOAD(half)) ||
        (current&~7u)!=(frame_control&~7u) ||
        (current&~7u)!=(job->observed_control&~7u) ||
        !__atomic_compare_exchange_n(&control,&current,current,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
    /* A verified image-pipeline notice, not SDK submission, admits a job.
     * Later JPEG delivery/release may drain a pre-trigger job after full press.
     * The control stamp excludes post-freeze notices even in the same ms.
     */
    z72_u32 post=(job->observed_control&FROZEN)!=0;
    if (post) return 0;
    if (!post && (current&FROZEN) && LOAD(trigger_tick)-observed>durations[duration_index]) {
        return 0;
    }
    if (!ring_enter()) {
        ++busy_drops; ++ring_drops; ++window_limited;
        return 0;
    }
    if (fallback[7]==CARD_SHOT) for (z72_u32 i=0;i<RING_SLOTS;++i)
        if (ring[i].state==2 && ring[i].order==order && quality_type[i]==mode) {
            ring_leave(); return 0;
        }
    z72_u32 total=WORD(record+0x18),parts[6][4],sum=0,n=0,result=0;
    if (WORD(record+0x1c) || total<8 || total>RING_BYTES-511u || WORD(record+0x34)>1) {
        result=3;
    }
    for (z72_u32 i=0;!result && i<((Z72_PRE_QUALITY && mode==1) ? 4u : 6u);++i) {
        z72_u32 component=CALL(0x104ef019u,z72_u32,z72_u32,z72_u32)(mode,i);
        z72_u32 r=CALL(0x104eefc5u,z72_u32,z72_u32,z72_u32,z72_u32,void *)(mode,record,component,parts[n]);
        if (r==1) continue;
        if (r || !parts[n][0] || parts[n][1]<parts[n][2] || parts[n][2]>sizeof(ring_zeros)) {
            result=3; break;
        }
        /* 104ef81e loads {total,padding} from descriptor+4; 104ef82a
         * subtracts them. +0xc is metadata/capacity for the alternate object
         * writer, not the amount to subtract in the file assembler.
         */
        z72_u32 bytes=parts[n][1]-parts[n][2];
        if (bytes>total-sum || parts[n][2]>total-sum-bytes || parts[n][0]>0xffffffffu-bytes) {
            result=3; break;
        }
        sum+=bytes+parts[n][2]; ++n;
    }
    if (!result && sum!=total) {
        result=3;
    }
    z72_u32 slot=RING_SLOTS;
    if (!result) {
        /* Another output may have finished while this task was preempted
         * before ring_enter. Use current time to expire those newer entries.
         */
        ring_expire((LOAD(control)&FROZEN) ? LOAD(trigger_tick) : tick(),current&~7u);
        slot=ring_reserve((total+511u)&~511u
            ,order,mode
        );
        if (slot==RING_SLOTS) {
            ++ring_drops; ++window_limited;
        }
    }
    if (!result && slot<RING_SLOTS) {
        struct cached_jpeg *f=&ring[slot];
        z72_u32 offset=0;
        CALL(0x1034f9edu,void,const void *,z72_u32)(ring_zeros,sizeof(ring_zeros));
        for (z72_u32 i=0;i<n && !result;++i) {
            z72_u32 bytes=parts[i][1]-parts[i][2],done=0;
            while (done<bytes && !result) {
                z72_u32 count=bytes-done;
                if (count>0x100000u) count=0x100000u;
                result=ring_copy_span(slot,offset,parts[i][0]+done,count,WORD(record+0x34));

                done+=count; offset+=count;
            }
            if (!result && parts[i][2]) {
                result=ring_copy_span(slot,offset,(z72_u32)ring_zeros,parts[i][2],0);

                offset+=parts[i][2];
            }
        }
        if (!result) {
            CALL(0x1034fa29u,void,void *,z72_u32)(ring_signature,sizeof(ring_signature));
            result=ring_copy_bytes((z72_u32)ring_signature,f->address,8,0);
            CALL(0x1034fa29u,void,void *,z72_u32)(ring_signature,sizeof(ring_signature));

            if (!result && (
                mode==1 ? !((ring_signature[0]=='I' && ring_signature[1]=='I' &&
                    ring_signature[2]==42 && !ring_signature[3]) ||
                    (ring_signature[0]=='M' && ring_signature[1]=='M' &&
                    !ring_signature[2] && ring_signature[3]==42)) :
                ring_signature[0]!=0xff || ring_signature[1]!=0xd8)) {
                result=3;
            }
        }
        if (result) {
            /* A native DMA timeout has no proven cancellation guarantee. Do
             * not return this destination block to a pool for later reuse.
             */
            f->state=3; quarantined_bytes+=f->capacity; ++copy_failures;
        } else {
            f->size=total; f->ready_tick=observed; f->generation=current&~7u;
            f->order=order;
            if (job->request && job->request<=CARD_RECORDS) {
                ring_card_job[slot]=job->request;
            }
            quality_type[slot]=mode; quality_complete[slot]=0;
            f->state=2; ++ring_count; ++published; complete_tick=tick();
            z72_u32 mask=0;
            for (z72_u32 i=0;i<RING_SLOTS;++i)
                if (ring[i].state==2 && ring[i].order==order) mask|=1u<<quality_type[i];
            if (mask==quality_mask) for (z72_u32 i=0;i<RING_SLOTS;++i)
                if (ring[i].state==2 && ring[i].order==order) quality_complete[i]=1;
        }
    }
    last_copy_ms=tick()-source_tick;
    if (last_copy_ms>max_copy_ms) max_copy_ms=last_copy_ms;
    ring_leave(); return result;
}

static void batch_track(z72_u32 event,z72_u32 request)
{
    if (fallback[7]!=1 || (event!=0x041b0001u && event!=0x041b0090u && event!=0x041b0095u &&
        !(Z72_PRE_CONTINUOUS && !event)) ||
        !pre_capture_ram(request,0x4bdc)) return;
    z72_u32 owner=WORD(request+0xc),context=pre_capture_ram(owner,0x4f8) ? WORD(owner+0x4f4) : 0;
    if (!pre_capture_ram(context,0x3400) || (BYTE(context+0x27fa)!=1 && BYTE(context+0x27fa)!=2)) return;
    z72_u32 token=WORD(request+0x4bd8),slot=WORD(request+0x4bc8);
    for (z72_u32 i=0;i<BATCH_JOBS;++i) if (LOAD(jobs[i].request)==request &&
        LOAD(jobs[i].claimed)==2 && jobs[i].token==token && jobs[i].slot==slot && jobs[i].context==context)
    {
        if (event) return; /* A repeated notice is not a new output lifetime. */
        /* Only the validated local writer may reopen a completed identity.
         * Native address/token/sequence/context values can all be recycled;
         * its live one-JPEG record is the ownership proof, not these scalars.
         * A duplicate completed writer has count zero and cannot reach here.
         */
        ++stream[12]; break;
    }
    for (z72_u32 i=0;i<BATCH_JOBS;++i) if (LOAD(jobs[i].request)==request && LOAD(jobs[i].claimed)!=2) {
        /* The early 0001 notification may precede wrapper-token setup. Keep
         * the original ordering stamp, then refine identity before export.
         */
        if (!LOAD(jobs[i].claimed)) { jobs[i].token=token; jobs[i].slot=slot; jobs[i].context=context; }
        return;
    }
    /* Keep completed identities until the next source needs a retired slot.
     * Reserve atomically so preempting master/peer notifications cannot publish
     * two different jobs into the same partially initialized entry.
     */
    for (z72_u32 attempt=0;attempt<=Z72_PRE_CONTINUOUS;++attempt)
    for (z72_u32 i=0;i<BATCH_JOBS;++i) {
        z72_u32 empty=0;
        if (attempt) {
            empty=LOAD(jobs[i].request);
            if (!pre_capture_ram(empty,0x4bdc) || !stream_reusable(i)) continue;
        }
        if (!__atomic_compare_exchange_n(&jobs[i].request,&empty,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) continue;
        if (attempt) stream_recycled(i);
        jobs[i].token=token; jobs[i].slot=slot; jobs[i].context=context;
        jobs[i].order=__atomic_add_fetch(&job_sequence,1,__ATOMIC_RELAXED); jobs[i].claimed=0;
        quality_expected[i]=quality_received[i]=quality_stem[i]=quality_result[i]=0;
        z72_u32 stamp=LOAD(control);
        jobs[i].observed_tick=tick();
        if (!__atomic_compare_exchange_n(&control,&stamp,stamp,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) stamp|=FROZEN;
        jobs[i].observed_control=stamp;
        STORE(jobs[i].request,request);
        z72_u32 created=__atomic_add_fetch(&batch_created,1,__ATOMIC_RELEASE);
        z72_u32 backlog=created-LOAD(batch_seen);
        if (backlog>LOAD(stream[10])) STORE(stream[10],backlog);
        return;
    }
    __atomic_fetch_or(&stream[3],0x40,__ATOMIC_RELAXED);
}
static z72_u32 batch_claim(z72_u32 request)
{
    for (z72_u32 i=0;i<BATCH_JOBS;++i) if (LOAD(jobs[i].request)==request) {
        z72_u32 empty=0;
        if (__atomic_compare_exchange_n(&jobs[i].claimed,&empty,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            return i+1;
        }
    }
    return 0;
}
