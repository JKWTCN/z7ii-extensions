/* SPDX-License-Identifier: MIT */

enum {
    LIVE_CODEC_SLOT=0xb1d41b2cu, LIVE_CODEC_NATIVE=0x1075bb95u,
    LIVE_CODEC_STATE=0xb1808d48u, LIVE_CODEC_CONFIG=LIVE_CODEC_STATE+0x2cu,
    LIVE_CODEC_CB=LIVE_CODEC_STATE+8u, LIVE_CODEC_CB_NATIVE=0x104861bbu,
    LIVE_CODEC_PARAMS=0xb1d41c4cu, LIVE_LAYOUT=0xb1d41c70u,
    LIVE_OUTPUT_RING=0xb1d41f20u, LIVE_OUTPUT_BUNDLE=0xb1d4d71cu, LIVE_OUTPUT_REJECTED=0xb1f58f9cu,
    LIVE_MUX_WORK=0xb1f58dc8u, LIVE_MUX_OFFSET=0x800u,
    LIVE_W=2070u, LIVE_H=1380u, LIVE_PITCH=2080u, LIVE_ROWS=1392u,
    LIVE_CROP_LEFT=0u,
    LIVE_UV=(LIVE_PITCH*(LIVE_ROWS+4u)+255u)&~255u,
    LIVE_BYTES=LIVE_UV+LIVE_PITCH*(LIVE_ROWS/2u),
    LIVE_WORK_STRIDE=LIVE_PITCH*LIVE_ROWS*3u/2u,
    LIVE_WORK_BYTES=3u*LIVE_WORK_STRIDE+0x8000u,
    LIVE_NAL_LIMIT=256u
};
static u32 live_alloc(u32 bytes,u32 alignment,u32 *owner)
{
    const u32 capacity=bytes+alignment-1u;
    for (u32 pool=0;pool<2u;++pool) {
        const u32 id=WORD(0xb1f7cbacu+20u*pool);
        u32 info[4];
        if ((int)id<=0 || CALL(0x10104788u,int,u32,u32 *)(id,info) || info[1] ||
            info[3]<capacity || info[2]<capacity+0x200000u) continue;
        const u32 raw=CALL(0x1034fe31u,u32,u32,u32)(capacity,pool);
        if (!raw) continue;
        const u32 address=(raw+alignment-1u)&~(alignment-1u);
        if (address>=raw && address<=0xffffffffu-bytes && z72_raw_identity_span(address,bytes)) {
            *owner=raw;
            return address;
        }
        CALL(0x1034fe7fu,void,u32)(raw);
    }
    return 0;
}

static _Alignas(64) u8 live_config_code[0x230], live_config_tail[0x15c];
static u32 live_codec_active, live_layout_before[6];
static u32 live_gop_before;
static u32 live_workspace,live_codec_setup,live_codec_configured,live_sps_size;
static u8 live_sps[LIVE_NAL_LIMIT];
static void live_set_crop(u32 result)
{
    store(&live_codec_configured,0u);
    const u32 config=WORD(LIVE_CODEC_CONFIG);
    if (result || !known_ram(config,0x70u)) return;
    if (HALF(config+2u)!=LIVE_PITCH || HALF(config+4u)!=LIVE_ROWS ||
        BYTE(config+0x60u)!=100u || WORD(config+0x64u) || WORD(config+0x68u) || WORD(config+0x6cu)) return;
    BYTE(config+0x61u)=50u;
    HALF(config+0x68u)=LIVE_CROP_LEFT/2u;
    HALF(config+0x6au)=(LIVE_PITCH-LIVE_W-LIVE_CROP_LEFT)/2u;
    HALF(config+0x6eu)=(LIVE_ROWS-LIVE_H)/2u;
    WORD(config+0x64u)=1u;
    store(&live_codec_configured,1u);
}

static int live_build_codec(void)
{
    if (copy_code(live_config_code,0x104a2380u,0xdcu,0xb39350e0u) ||
        copy_code(live_config_tail,0x104a245cu,0x52u,0x9f1f788au)) return 0;
    const u32 base=(u32)live_config_code, tail=(u32)live_config_tail;
    WORD(base+0x224u)=0xb1808d9cu;
    WORD(base+0x22cu)=0xb1d41c40u;
    /* Retain the FHD/25p profile and change its two coded-raster arguments. */
    WORD(base+0x34u)=0x0220f640u;  /* movw r2,#2080 */
    WORD(base+0x38u)=0x5370f240u;  /* movw r3,#1392 */
    write_call(base+0xd8u,base+0xf4u,0x104b90efu);
    HALF(base+0xdcu)=0xb501u;
    write_call(base+0xdeu,base+0xfcu,(u32)live_set_crop);
    HALF(base+0xe2u)=0xe8bdu;
    HALF(base+0xe4u)=0x4001u;
    HALF(base+0xe6u)=0xe001u;
    write_stub(base+0xecu,tail|1u);

    /* Keep startup's native scratch registration with the larger stride.
     * Only the FHD branch enters this copy. */
    HALF(tail+0x1cu)=0xbf00u;
    HALF(tail+0x52u)=0xe001u;
    write_stub(tail+0x58u,0x104a24afu);
    write_call(tail+0x0eu,tail+0x60u,0x103606e5u);
    WORD(tail+0x148u)=WORD(0x104a25a4u);
    WORD(tail+0x150u)=WORD(0x104a25acu);
    WORD(tail+0x154u)=WORD(0x104a25b0u);
    WORD(tail+0x158u)=LIVE_WORK_STRIDE;
    clean_code(live_config_code,sizeof(live_config_code));
    clean_code(live_config_tail,sizeof(live_config_tail));
    sync_code();
    return 1;
}

static int live_workspace_layout(u32 base,u32 stride)
{
    return base && !(base&255u) && base<=0xffffffffu-(3u*stride+0x8000u) &&
        WORD(LIVE_LAYOUT+8u)==base && WORD(LIVE_LAYOUT+12u)==stride &&
        WORD(LIVE_LAYOUT+16u)==base+stride && WORD(LIVE_LAYOUT+20u)==2u*stride &&
        WORD(LIVE_LAYOUT+24u)==base+3u*stride && WORD(LIVE_LAYOUT+28u)==0x8000u;
}

static void live_codec_task(u32 events)
{
    if ((events&6u) && load(&live_codec_active))
        __atomic_fetch_or(&og_record_trace[OG_REC_CODEC_STOP_EVENTS],events,__ATOMIC_RELAXED);
    if (!(events&1u) || BYTE(LIVE_CODEC_STATE) ||
        load(&state)!=WIDE || live_codec_setup) {
        const u32 phase=BYTE(LIVE_CODEC_STATE);
        if ((events&4u) && (phase==6u || phase==7u)) og_record_detach_notice();
        CALL(LIVE_CODEC_NATIVE,void,u32)(events);
        if (!BYTE(LIVE_CODEC_STATE) && __atomic_exchange_n(&live_codec_active,0u,__ATOMIC_ACQ_REL)) {
            if (HALF(LIVE_CODEC_PARAMS+2u)==1u) HALF(LIVE_CODEC_PARAMS+2u)=live_gop_before;
            if (live_workspace_layout(live_workspace,LIVE_WORK_STRIDE)) {
                for (u32 i=0;i<6u;++i) WORD(LIVE_LAYOUT+8u+4u*i)=live_layout_before[i];
            }
        }
        return;
    }
    live_codec_setup=1u;
    if (BYTE(LIVE_CODEC_PARAMS)!=1u || BYTE(LIVE_CODEC_PARAMS+1u)!=3u) {
        CALL(LIVE_CODEC_NATIVE,void,u32)(events);
        return;
    }
    const int source_ready=og_record_ready();
    if (!load(&raw_kept) || !source_ready) {
        CALL(LIVE_CODEC_NATIVE,void,u32)(events);
        return;
    }
    if (!live_workspace || !live_workspace_layout(WORD(LIVE_LAYOUT+8u),0x2fd000u)) {
        CALL(LIVE_CODEC_NATIVE,void,u32)(events);
        return;
    }
    for (u32 i=0;i<6u;++i) live_layout_before[i]=WORD(LIVE_LAYOUT+8u+4u*i);
    WORD(LIVE_LAYOUT+8u)=live_workspace;
    WORD(LIVE_LAYOUT+12u)=LIVE_WORK_STRIDE;
    WORD(LIVE_LAYOUT+16u)=live_workspace+LIVE_WORK_STRIDE;
    WORD(LIVE_LAYOUT+20u)=2u*LIVE_WORK_STRIDE;
    WORD(LIVE_LAYOUT+24u)=live_workspace+3u*LIVE_WORK_STRIDE;
    /* Stock M=1 selects zero B pictures and keeps input batches in arrival order. */
    live_gop_before=HALF(LIVE_CODEC_PARAMS+2u);
    HALF(LIVE_CODEC_PARAMS+2u)=1u;
    CALL((u32)live_config_code|1u,void,void)();
    store(&og_record_trace[OG_REC_LAYOUT_APPLIED],load(&live_codec_configured));
    if (load(&live_codec_configured)) og_record_attach_notice();
    store(&live_codec_active,1u);
    BYTE(LIVE_CODEC_STATE)=BYTE(LIVE_CODEC_PARAMS+0x10u) ? 3u : 1u;
    CALL(0x103610cdu,void,u32,u32)(LIVE_CODEC_STATE+0x10u,1u);
    if (events&~1u) live_codec_task(events&~1u);
}

static u32 live_be16(u32 address)
{
    return (u32)BYTE(address)<<8 | BYTE(address+1u);
}

static u32 live_be32(u32 address)
{
    return live_be16(address)<<16 | live_be16(address+2u);
}

static void live_set_be16(u32 address,u32 value)
{
    BYTE(address)=value>>8;
    BYTE(address+1u)=value;
}

static int live_output_span(u32 address,u32 bytes)
{
    if (!bytes || address>0xffffffffu-bytes) return 0;
    for (u32 i=0;i<2u;++i) {
        const u32 base=WORD(LIVE_OUTPUT_RING+8u*i), size=WORD(LIVE_OUTPUT_RING+8u*i+4u);
        if (base && address>=base && bytes<=size && address-base<=size-bytes)
            return z72_raw_identity_span(address,bytes);
    }
    return 0;
}

static void live_output(u32 event,u32 bundle)
{
    const int active=load(&live_codec_active);
    const int output=active && event==0x420c0003u && bundle==LIVE_OUTPUT_BUNDLE;
    u32 status=0,payload=0;
    if (output) {
        __atomic_fetch_add(&og_record_trace[OG_REC_OUTPUT_NOTICES],1u,__ATOMIC_RELAXED);
        store(&og_record_trace[OG_REC_LAST_OUTPUT_US],clock_us());
        status=WORD(bundle);
        payload=WORD(bundle+0x3c8u);
        if (WORD(bundle+0x3ccu)==1u) {
            const u32 first=WORD(bundle+0x3d0u), bytes=WORD(bundle+0x3d4u);
            const u32 second=WORD(bundle+0x3d8u), rest=WORD(bundle+0x3dcu);
            if (!load(&live_sps_size) && bytes<=LIVE_NAL_LIMIT && rest<=LIVE_NAL_LIMIT-bytes &&
                live_output_span(first,bytes) && (!rest || live_output_span(second,rest))) {
                for (u32 i=0;i<bytes;++i) live_sps[i]=BYTE(first+i);
                for (u32 i=0;i<rest;++i) live_sps[bytes+i]=BYTE(second+i);
                store(&live_sps_size,bytes+rest);
            }
        }
    }
    if (active && (event==0x420c0081u || event==0x420c0082u))
        store(&og_record_trace[OG_REC_OUTPUT_FAILURE_EVENT],event);
    CALL(LIVE_CODEC_CB_NATIVE,void,u32,u32)(event,bundle);
    /* 0x104861ba latches rejection for an invalid bundle or full output queue. */
    if (output && WORD(LIVE_OUTPUT_REJECTED) && !load(&og_record_trace[OG_REC_OUTPUT_REJECTED_US])) {
        store(&og_record_trace[OG_REC_OUTPUT_STATUS],status);
        store(&og_record_trace[OG_REC_OUTPUT_PAYLOAD],payload);
        og_trace_record_time(OG_REC_OUTPUT_REJECTED_US);
    }
}

static int live_mux_sps(u32 entry,u32 capacity)
{
    const u32 length=live_be32(entry), n=load(&live_sps_size);
    if (n<=4u || live_sps[0] || live_sps[1] || live_sps[2] ||
        live_sps[3]!=1u || live_sps[4]!=0x67u || length>0x2710u ||
        length>capacity || live_be32(entry+4u)!=0x61766331u) return 0;
    for (u32 offset=0x56u;offset+8u<=length;) {
        const u32 child=entry+offset, bytes=live_be32(child);
        if (bytes<8u || bytes>length-offset) return 0;
        if (live_be32(child+4u)==0x61766343u) {
            if (bytes<12u+n || BYTE(child+8u)!=1u || (BYTE(child+13u)&31u)!=1u ||
                live_be16(child+14u)!=n-4u) return 0;
            for (u32 i=4u;i<n;++i) if (BYTE(child+12u+i)!=live_sps[i]) return 0;
            return 1;
        }
        offset+=bytes;
    }
    return 0;
}

static int live_known_raster(u32 width,u32 height)
{
    return (width==ENC_WIDTH && height==ENC_HEIGHT) || (width==LIVE_W && height==LIVE_H) ||
        (width==LIVE_PITCH && height==LIVE_ROWS);
}

/* Called by the shared movie mux immediately before it builds the track. */
static void og_mux_header(u32 context)
{
    if (!load(&live_codec_configured)) return;
    const u32 work=WORD(LIVE_MUX_WORK), size=WORD(LIVE_MUX_WORK+4u);
    if (!work || (context&3u) || context-work!=LIVE_MUX_OFFSET ||
        size<LIVE_MUX_OFFSET+0x710u || size>~work) return;

    const u32 entry=WORD(context+0x1f0u), end=work+size;
    const u32 capacity=entry>=context && entry<end ? end-entry : 0u;
    if (BYTE(context)>1u || !WORD(context+0x464u) || capacity<0x56u ||
        !live_mux_sps(entry,capacity) ||
        !live_known_raster(WORD(context+0x430u),WORD(context+0x434u)) ||
        !live_known_raster(live_be16(entry+0x20u),live_be16(entry+0x22u))) return;

    WORD(context+0x430u)=LIVE_W;
    WORD(context+0x434u)=LIVE_H;
    live_set_be16(entry+0x20u,LIVE_W);
    live_set_be16(entry+0x22u,LIVE_H);
    store(&og_record_trace[OG_REC_MUX_HEADER],1u);
}
