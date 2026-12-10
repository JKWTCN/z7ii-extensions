/* SPDX-License-Identifier: MIT */

enum {
    ISP_AUX_CAPTURE_CONFIG=0xb25eef64u, ISP_AUX_SFLT_CONFIG=0xb2363144u,
    ISP_AUX_DMA_BANKS=0xb26b42f8u,
    ISP_AUX_SOURCE_POOL=0xb26b4ce0u, ISP_AUX_PAIR_POOL=0xb26b4ce8u,
    ISP_AUX_SOURCE_SLOT=0x663400u, ISP_AUX_PAIR_SLOT=0xe85200u,
    ISP_AUX_HALF_OFFSET=0xc6b400u, ISP_AUX_SCRATCH_BYTES=0x200000u,
    ISP_AUX_WIDTH=(RAW_WIDTH+3u)/4u, ISP_AUX_HALF_WIDTH=(RAW_WIDTH+7u)/8u,
    ISP_AUX_ROWS=(RAW_HEIGHT+3u)/4u, ISP_AUX_HALF_ROWS=(RAW_HEIGHT+7u)/8u,
    ISP_AUX_WIDE_ROWS=(RAW_TEST+3u)/4u, ISP_AUX_WIDE_HALF_ROWS=(RAW_TEST+7u)/8u,
    ISP_AUX_PITCH=2336u, ISP_AUX_HALF_PITCH=784u
};

_Static_assert(ISP_AUX_PITCH*ISP_AUX_WIDE_ROWS<=ISP_AUX_SOURCE_SLOT,"Auxiliary input must fit one slot");
_Static_assert(ISP_AUX_PITCH*ISP_AUX_WIDE_ROWS+0x4900u<=ISP_AUX_HALF_OFFSET &&
               ISP_AUX_HALF_PITCH*ISP_AUX_WIDE_HALF_ROWS<=ISP_AUX_PAIR_SLOT-ISP_AUX_HALF_OFFSET,
               "Both auxiliary outputs and the single-shot offset must fit one slot");

static int isp_aux_active(void)
{
    return load(&og_isp_aux_source_hook)==Z72_INLINE_READY &&
        load(&og_isp_aux_sflt_hook)==Z72_INLINE_READY &&
        load(&raw_kept) && load(&wide_input) && !WORD(PENDING_STOP);
}

static int isp_aux_slot(u32 address,u32 handle_ptr,u32 type,u32 stride)
{
    const u32 handle=WORD(handle_ptr),index=handle&0xffffu;
    if (handle>>16!=type || index>=10u) return 0;
    const u32 arena=WORD(0xb1e93ffcu+0x38u*type+4u*(index+1u));
    if (!known_ram(arena,20u) || WORD(arena)!=handle || WORD(arena+12u)!=stride) return 0;
    const u32 count=WORD(arena+16u),base=WORD(arena+4u);
    /* The stock class 0x20 and 0x22 pools live at 0x5df45400 and 0x5f94a400. */
    if (!count || count>4u || WORD(arena+8u)!=count*stride || !base ||
        base>0xffffffffu-0x1ffu-count*stride) return 0;
    u32 slot=(base+0x1ffu)&~0x1ffu;
    for (u32 i=0;i<count;++i,slot+=stride)
        if (address==slot) return 1;
    return 0;
}

static int isp_aux_stock_source(u32 source)
{
    return known_ram(source,0x2cu) && HALF(source+0x1au)==ISP_AUX_WIDTH &&
        HALF(source+0x1cu)==ISP_AUX_ROWS && HALF(source+0x1eu)==ISP_AUX_PITCH &&
        isp_aux_slot(WORD(source+0x28u),ISP_AUX_SOURCE_POOL,0x20u,ISP_AUX_SOURCE_SLOT);
}

/* 0x1023ca00 has already published bank 0 when it calls the geometry
 * writer. 0x1023c4b4 refreshes the selected bank from the same queue.
 * The work item's +0x8c frame descriptor is filled later by 0x1023bea0. */
static int isp_aux_dma_bank(void)
{
    const u32 bank=BYTE(ISP_AUX_DMA_BANKS);
    if (bank>1u || BYTE(ISP_AUX_DMA_BANKS+1u)!=3u) return 0;
    const u32 addresses=ISP_AUX_DMA_BANKS+0x10u+0x10u*bank;
    for (u32 i=0;i<4u;++i)
        if (!isp_aux_slot(WORD(addresses+4u*i),ISP_AUX_SOURCE_POOL,0x20u,ISP_AUX_SOURCE_SLOT))
            return 0;
    return 1;
}

/* Both auxiliary DMA startup and its online update call 0x1023a984.
 * This rectangle still comes from work+0x68 after the primary DMA and
 * ISP start using their expanded shadow descriptors. */
static void isp_aux_source_geometry(const u32 *rect)
{
    void (*const native)(const u32 *)=CALL(0x1020c6adu,void,const u32 *);
    const u32 config=ISP_AUX_CAPTURE_CONFIG;
    if (!isp_aux_active() || rect[0] || rect[1]!=(RAW_WIDTH|(RAW_HEIGHT<<16)) ||
        rect[2] || BYTE(config+8u)!=11u || BYTE(config+9u)!=4u ||
        !stock_raster(WORD(config+0x10u),RAW_WIDTH,RAW_STRIDE,RAW_HEIGHT) ||
        !isp_aux_dma_bank()) {
        native(rect);
        return;
    }

    const u32 wide[3]={0u,RAW_WIDTH|(RAW_TEST<<16),0u};
    native(wide);
    store(&og_record_trace[OG_REC_ISP_AUX_SOURCE_ROWS],RAW_TEST);
}

static __attribute__((naked)) void isp_aux_sflt_native(const u32 *args,u32 raw,u32 source,
                                                       u32 pair,u32 stream,u32 command)
{
    __asm__ volatile("push.w {r4-r11, lr}\n\t"
                     "movw ip, #0x3e65\n\t"
                     "movt ip, #0x102b\n\t"
                     "bx ip");
}

/* SFLT uses the class 0x20 input height to generate all ten passes. Its
 * streaming path also uses the two class 0x22 heights to place scratch
 * regions. The ISP's aux readers keep the original bank addresses/pitches. */
static void isp_aux_sflt(const u32 *args,u32 raw,u32 source,u32 pair,u32 stream,u32 command)
{
    const u32 context=(u32)args;
    if (!isp_aux_active() || context!=ISP_AUX_SFLT_CONFIG || stream>1u ||
        BYTE(context+0x140u)!=10u || BYTE(context+0x141u)!=1u ||
        !known_ram(command,0x450u) || !isp_aux_stock_source(source) || !known_ram(pair,0x44u))
        goto stock;
    const u32 work=WORD(context+0x148u);
    if (!known_ram(work,0x148u) || BYTE(work+0xdu)!=RAW_TYPE ||
        !isp_fx_hd_capture(WORD(work+0x144u))) goto stock;
    const u32 base=WORD(pair+0x2cu);
    if (HALF(pair+0x1eu)!=ISP_AUX_WIDTH || HALF(pair+0x20u)!=ISP_AUX_ROWS ||
        HALF(pair+0x22u)!=ISP_AUX_PITCH || HALF(pair+0x32u)!=ISP_AUX_HALF_WIDTH ||
        HALF(pair+0x34u)!=ISP_AUX_HALF_ROWS || HALF(pair+0x36u)!=ISP_AUX_HALF_PITCH ||
        !isp_aux_slot(base,ISP_AUX_PAIR_POOL,0x22u,ISP_AUX_PAIR_SLOT) ||
        WORD(pair+0x40u)!=base+ISP_AUX_HALF_OFFSET) goto stock;
    const u32 job=WORD(context+0x144u);
    if (!known_ram(job,8u)) goto stock;
    const u32 scratch=WORD(job+4u);
    if (!known_ram(scratch,8u) || !WORD(scratch) ||
        WORD(scratch)>0xffffffffu-ISP_AUX_SCRATCH_BYTES ||
        WORD(scratch+4u)<ISP_AUX_SCRATCH_BYTES) goto stock;

    u32 expanded_source[0x2cu/4u],expanded_pair[0x44u/4u];
    for (u32 i=0;i<sizeof(expanded_source)/sizeof(u32);++i) expanded_source[i]=WORD(source+4u*i);
    for (u32 i=0;i<sizeof(expanded_pair)/sizeof(u32);++i) expanded_pair[i]=WORD(pair+4u*i);
    HALF((u32)expanded_source+0x1cu)=ISP_AUX_WIDE_ROWS;
    HALF((u32)expanded_pair+0x20u)=ISP_AUX_WIDE_ROWS;
    HALF((u32)expanded_pair+0x34u)=ISP_AUX_WIDE_HALF_ROWS;
    isp_aux_sflt_native(args,raw,(u32)expanded_source,(u32)expanded_pair,stream,command);
    store(&og_record_trace[OG_REC_ISP_AUX_ROWS],HALF(command+0x7au));
    store(&og_record_trace[OG_REC_ISP_AUX_HALF_ROWS],HALF(command+0xe2u));
    __atomic_fetch_or(&og_record_trace[OG_REC_ISP_AUX_COMMANDS],1u<<stream,__ATOMIC_RELAXED);
    return;

stock:
    isp_aux_sflt_native(args,raw,source,pair,stream,command);
}

static void install_isp_aux_hooks(void)
{
    static const struct z72_inline_site sflt={
        .site=0x102b3e60u,.original=0x4ff0e92du,.continuation=0xf8d04682u,.island=0x100ffef0u
    };
    static const struct z72_inline_site capture={
        .site=0x1023a9cau,.original=0xfe6ff7d1u,.continuation=0xbd3e4620u,.island=0x100ffef8u
    };
    if (load(&og_isp_aux_sflt_hook)!=Z72_INLINE_READY)
        store(&og_isp_aux_sflt_hook,z72_inline_entry_install(&sflt,(u32)isp_aux_sflt));
    if (load(&og_isp_aux_sflt_hook)==Z72_INLINE_READY && load(&og_isp_aux_source_hook)!=Z72_INLINE_READY)
        store(&og_isp_aux_source_hook,z72_inline_call_install(&capture,(u32)isp_aux_source_geometry));
}
