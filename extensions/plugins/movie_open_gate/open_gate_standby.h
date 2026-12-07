/* SPDX-License-Identifier: MIT */

enum {
    OG_STANDBY_TYPE=0x1du, OG_STANDBY_DESC=0x68u, OG_STANDBY_ISP_HANDLE=0xb26b4cd0u,
    OG_STANDBY_HALF_PITCH=1392u, OG_STANDBY_HALF_H=CFB_TEST/2u,
    OG_STANDBY_ISP_W=1372u, OG_STANDBY_ISP_PITCH=1376u, OG_STANDBY_ISP_STOCK=770u,
    OG_STANDBY_ISP_H=912u, OG_STANDBY_REFERENCE_H=1280u,
    OG_STANDBY_LCD_EVENT=0xb2bda528u, OG_STANDBY_LCD_DMA=0xb2bda670u,
    OG_STANDBY_READER_DMA=0xb2bd9c98u,
    OG_STANDBY_GRAPH_STATE=0xb238ba40u, OG_STANDBY_GRAPH_NODES=0xb2bdaaa0u,
    /* Capture type 0x1d selects the 0xb2bcf6ac dispatch table. */
    OG_STANDBY_WRITER_SLOT=0xb2bcedf4u, OG_STANDBY_SUBMIT_SLOT=0xb2bcf36cu,
    OG_STANDBY_COMPLETION_SLOT=0xb2bcf490u,
    OG_STANDBY_PLAN_SLOT=0xb2bcece8u, OG_STANDBY_PLAN_NATIVE=0x102677dfu,
    OG_STANDBY_PLAN_BYTES=0x490u, OG_STANDBY_PLAN_LITERALS=0x742u, OG_STANDBY_PLAN_STUBS=0x75au,
    OG_FULL_W=1024u, OG_FULL_H=682u, OG_FULL_ALLOC_H=704u
};

static u32 og_standby_ready,og_standby_frame,og_standby_request;
static _Alignas(4) u32 og_standby_input[RAW_SLOT_COUNT][14];
static _Alignas(4) u32 og_standby_half[2][OG_STANDBY_DESC/4u];
static int og_full_lcd(void);
static int og_full_body_desc(u32 desc);

static int og_standby_selected(void)
{
    const u32 movie=BYTE(RAW_MOVIE_PHASE), encoder=BYTE(RAW_ENCODER_PHASE);
    return load(&state)==WIDE && load(&wide_input) && !load(&raw_kept) && !WORD(PENDING_STOP) &&
        ((!movie && !encoder) || (load(&return_attempt) && movie<=3u && encoder<=3u && movie!=1u && encoder!=1u));
}

static int og_standby_window(void)
{
    return og_standby_selected() && BYTE(CAPTURE_TYPE)==OG_STANDBY_TYPE && geometry()==TEST_VIEW && profile();
}

static int og_standby_frame_work(u32 work)
{
    return load(&og_standby_ready) && og_standby_selected() && known_ram(work,0x148u) &&
        BYTE(work+0xdu)==OG_STANDBY_TYPE;
}

static int og_standby_work(u32 work)
{
    if (!og_standby_window() || !known_ram(work,0x148u) || BYTE(work+0xdu)!=OG_STANDBY_TYPE) return 0;
    const u32 capture=WORD(work+0x144u);
    return known_ram(capture,0x168cu) && BYTE(capture)==1u && !BYTE(capture+1u) && BYTE(capture+4u)==1u &&
        BYTE(capture+0x168au)==6u && BYTE(capture+0x4d4u)==4u && BYTE(capture+0x4d5u)==1u;
}

static u32 og_standby_isp_arena(void)
{
    const u32 handle=WORD(OG_STANDBY_ISP_HANDLE), index=handle&0xffffu;
    if (handle>>16!=0x1au || index>=10u) return 0;
    const u32 arena=WORD(0xb1e93ffcu+0x38u*0x1au+4u*(index+1u));
    if (!known_ram(arena,20u) || WORD(arena)!=handle) return 0;
    const u32 base=WORD(arena+4u), bytes=WORD(arena+8u), stride=WORD(arena+12u), count=WORD(arena+16u);
    return base && !(base&511u) && base<=0xffffffffu-bytes && count && count<=16u &&
        stride>=2u*OG_STANDBY_ISP_PITCH*OG_STANDBY_ISP_H && stride<0x10000000u &&
        bytes==stride*count ? arena : 0u;
}

static int og_standby_isp_slot(u32 desc,u32 arena)
{
    const u32 y=WORD(desc+0x2cu), base=WORD(arena+4u), stride=WORD(arena+12u);
    if (y<base || y-base>=WORD(arena+8u)) return 0;
    u32 next=base;
    while (next<y) next+=stride;
    return HALF(desc+0x18u)==2u && HALF(desc+0x1au)==OG_STANDBY_ISP_PITCH &&
        HALF(desc+0x1cu)==OG_STANDBY_ISP_PITCH && HALF(desc+0x1eu)==OG_STANDBY_ISP_W &&
        HALF(desc+0x22u)==OG_STANDBY_ISP_W && HALF(desc+0x20u)==OG_STANDBY_ISP_STOCK &&
        HALF(desc+0x24u)==OG_STANDBY_ISP_STOCK && WORD(desc+0x34u)==1u &&
        HALF(desc+0x3cu)==OG_STANDBY_ISP_W && HALF(desc+0x3eu)==OG_STANDBY_ISP_STOCK &&
        WORD(desc+0x40u)==1u && WORD(desc+0x44u)==((1080u<<16)|1920u) &&
        next==y &&
        WORD(desc+0x30u)==y+OG_STANDBY_ISP_PITCH*OG_STANDBY_ISP_STOCK &&
        z72_raw_identity_span(y,2u*OG_STANDBY_ISP_PITCH*OG_STANDBY_ISP_H);
}

static void og_standby_isp_expand(u32 desc)
{
    HALF(desc+0x20u)=OG_STANDBY_ISP_H;
    HALF(desc+0x24u)=OG_STANDBY_ISP_H;
    HALF(desc+0x3eu)=OG_STANDBY_ISP_H;
    HALF(desc+0x46u)=OG_STANDBY_REFERENCE_H;
    WORD(desc+0x30u)=WORD(desc+0x2cu)+OG_STANDBY_ISP_PITCH*OG_STANDBY_ISP_H;
}

/* The tile planner reads its own ISP descriptor before the Graph 6 copy.
 * Give it the same geometry while leaving the native work item intact. */
static u32 og_standby_plan_tiles(const u32 *args,u32 destination)
{
    const u32 desc=args[15], arena=og_standby_isp_arena();
    if (!args[1] && arena && known_ram(desc,OG_STANDBY_DESC) && og_standby_isp_slot(desc,arena)) {
        u32 local[18], expanded[OG_STANDBY_DESC/4u];
        for (u32 i=0;i<18u;++i) local[i]=args[i];
        for (u32 i=0;i<OG_STANDBY_DESC/4u;++i) expanded[i]=WORD(desc+4u*i);
        og_standby_isp_expand((u32)expanded);
        local[15]=(u32)expanded;
        return CALL(0x102b64b1u,u32,const u32 *,u32)(local,destination);
    }
    return CALL(0x102b64b1u,u32,const u32 *,u32)(args,destination);
}

static const u32 og_standby_plan_calls[][2]={
    {0x00eu,0x10361035u}, {0x016u,0x10361035u}, {0x01eu,0x10361035u},
    {0x0d6u,0x103f6a71u}, {0x0e0u,0x103f6bb3u}, {0x0f6u,0x102b6641u},
    {0x10cu,0x10361035u}, {0x114u,0x102b4ec3u}, {0x130u,0x102b5b21u},
    {0x174u,0x102b5b21u}, {0x19eu,0x10360f44u}, {0x1acu,0x10360f44u},
    {0x1b6u,0x1034fa5du}, {0x238u,0x103f6a83u}, {0x242u,0x103f6bb3u},
    {0x280u,0x1026a79bu}, {0x29au,0x102cebc5u}, {0x2a6u,0x102cec75u},
    {0x2deu,0x10437180u}, {0x2e6u,0x10437180u}, {0x31eu,0x10437180u}, {0x326u,0x10437180u},
    {0x348u,0x102ccdaf}, {0x3e6u,0x102ccd0fu}, {0x406u,0x102ccd0fu}, {0x40eu,0x10263a5bu},
    {0x450u,0x1034fb27u}, {0x45au,0x1034fcd9u}, {0x460u,0x1030d9a5u},
    {0x46cu,(u32)og_standby_plan_tiles}, {0x476u,0x1034fbafu}
};
static _Alignas(64) u8 og_standby_plan_code[2u+OG_STANDBY_PLAN_STUBS+sizeof(og_standby_plan_calls)];

static int og_standby_plan_build(void)
{
    const u32 entry=(u32)og_standby_plan_code+2u;
    if (copy_code((u8 *)entry,OG_STANDBY_PLAN_NATIVE&~1u,OG_STANDBY_PLAN_BYTES,0x33a82a56u) ||
        WORD(0x102677a4u)!=0x8ff0e8bdu || WORD(0x10267f20u)!=0xb2362d40u ||
        WORD(0x10267f34u)!=0x041b0042u) return 0;
    for (u32 i=0;i<24u;i+=4u)
        WORD(entry+OG_STANDBY_PLAN_LITERALS+i)=WORD(0x10267f20u+i);
    WORD(entry+OG_STANDBY_PLAN_BYTES+2u)=0x8ff0e8bdu;
    HALF(entry+0x48au)=0xe002u;
    u32 stub=entry+OG_STANDBY_PLAN_STUBS;
    for (u32 i=0;i<sizeof(og_standby_plan_calls)/sizeof(og_standby_plan_calls[0]);++i,stub+=8u)
        write_call(entry+og_standby_plan_calls[i][0],stub,og_standby_plan_calls[i][1]);
    clean_code(og_standby_plan_code,sizeof(og_standby_plan_code));
    sync_code();
    return 1;
}

static u32 og_standby_plan(u32 context)
{
    const u32 work=WORD(context+0xcu);
    const int wide=og_standby_frame_work(work) ||
        (og_standby_window() && known_ram(work,0x148u) && BYTE(work+0xdu)==OG_STANDBY_TYPE);
    const u32 entry=wide ? (u32)(og_standby_plan_code+2)|1u : OG_STANDBY_PLAN_NATIVE;
    return CALL(entry,u32,u32)(context);
}

/* CFB creates two class 0x1f field buffers via 0x1030cff0. The native
 * descriptor constructor aligns the slot base and places UV after Y. */
static int og_standby_half_slot(u32 desc)
{
    if (!known_ram(desc,OG_STANDBY_DESC) || HALF(desc+0x18u)!=1u ||
        HALF(desc+0x1au)!=OG_STANDBY_HALF_PITCH || HALF(desc+0x1cu)!=OG_STANDBY_HALF_PITCH ||
        HALF(desc+0x1eu)!=CFB_WIDTH || HALF(desc+0x22u)!=CFB_WIDTH ||
        HALF(desc+0x20u)!=CFB_STOCK/2u || HALF(desc+0x24u)!=CFB_STOCK/2u) return 0;
    const u32 slot=WORD(desc+4u);
    if (!known_ram(slot,8u)) return 0;
    const u32 base=WORD(slot), bytes=WORD(slot+4u), y=WORD(desc+0x2cu);
    const u32 need=2u*OG_STANDBY_HALF_PITCH*OG_STANDBY_HALF_H;
    return base && base<=0xffffffffu-bytes && base<=0xffffffffu-511u && y==((base+511u)&~511u) &&
        bytes>=need+y-base && WORD(desc+0x30u)==y+OG_STANDBY_HALF_PITCH*(CFB_STOCK/2u) &&
        z72_raw_identity_span(y,need);
}

static int og_standby_half_pair(u32 config)
{
    const u32 first=WORD(config+0x34cu), second=WORD(config+0x350u);
    if (first!=WORD(config+0x354u) || second!=WORD(config+0x358u) ||
        !og_standby_half_slot(first) || !og_standby_half_slot(second)) return 0;
    const u32 a=WORD(first+0x2cu), b=WORD(second+0x2cu);
    const u32 need=2u*OG_STANDBY_HALF_PITCH*OG_STANDBY_HALF_H;
    return a<b ? b-a>=need : a-b>=need;
}

static int og_standby_configure_isp(u32 config,u32 work,int starting)
{
    if (starting ? (!og_standby_work(work) || !og_full_lcd()) : !og_standby_frame_work(work)) return 0;
    const u32 route=BYTE(config+0x378u);
    if (WORD(config+4u)!=RAW_SLOT_COUNT || WORD(config+0x370u)!=1u || (route!=1u && route!=2u)) return 0;
    u32 seen=0,slots[RAW_SLOT_COUNT];
    for (u32 i=0;i<RAW_SLOT_COUNT;++i) {
        const u32 input=WORD(config+8u+4u*i);
        if (!stock_raster(input,CFB_WIDTH,CFB_PITCH,CFB_STOCK)) return 0;
        const u32 y=WORD(input+0x34u);
        for (u32 slot=0;slot<RAW_SLOT_COUNT;++slot) {
            if (y!=z72_raw_slot_address(slot)) continue;
            seen|=1u<<slot;
            slots[i]=slot;
            break;
        }
    }
    if (seen!=(1u<<RAW_SLOT_COUNT)-1u || !four_slots()) return 0;

    const u32 arena=og_standby_isp_arena();
    if (!arena) return 0;
    const u32 inline_bank=config+0x1acu;
    const int updates_banks=starting || WORD(inline_bank+4u);
    if (updates_banks)
        for (u32 i=0;i<RAW_SLOT_COUNT;++i) {
            if (!og_standby_isp_slot(inline_bank+i*OG_STANDBY_DESC,arena)) return 0;
        }
    if (starting) {
        if (!og_standby_half_pair(config)) return 0;
        for (u32 i=0;i<2u;++i) {
            const u32 output=WORD(config+0x34cu+4u*i), expanded=(u32)og_standby_half[i];
            for (u32 j=0;j<OG_STANDBY_DESC/4u;++j) WORD(expanded+4u*j)=WORD(output+4u*j);
            HALF(expanded+0x20u)=OG_STANDBY_HALF_H;
            HALF(expanded+0x24u)=OG_STANDBY_HALF_H;
            WORD(expanded+0x30u)=WORD(output+0x2cu)+OG_STANDBY_HALF_PITCH*OG_STANDBY_HALF_H;
            WORD(config+0x34cu+4u*i)=expanded;
            WORD(config+0x354u+4u*i)=expanded;
        }
    }
    for (u32 i=0;i<RAW_SLOT_COUNT;++i) {
        const u32 input=WORD(config+8u+4u*i), shadow=(u32)og_standby_input[slots[i]];
        if (starting) {
            for (u32 j=0;j<14u;++j) WORD(shadow+4u*j)=WORD(input+4u*j);
            HALF(shadow+0x2au)=CFB_TEST;
            HALF(shadow+0x2eu)=CFB_TEST;
        }
        WORD(config+8u+4u*i)=shadow;
        if (updates_banks) og_standby_isp_expand(inline_bank+i*OG_STANDBY_DESC);
    }
    return 1;
}

static void og_standby_graph(u32 config,u32 count)
{
    /* Change the scaler and LCD writer together in the native Graph 6 copy.
     * Keep the work item's descriptor and the LCD slot addresses intact. */
    const u32 arena=og_standby_isp_arena();
    if (!arena) return;
    int lcd=og_full_lcd();
    for (u32 i=0;i<count;++i) {
        if (!og_standby_isp_slot(config+0x14u+i*OG_STANDBY_DESC,arena)) return;
        if (lcd) lcd=og_full_body_desc(config+0x254u+i*OG_STANDBY_DESC);
    }
    for (u32 i=0;i<count;++i) {
        og_standby_isp_expand(config+0x14u+i*OG_STANDBY_DESC);
        if (lcd) {
            const u32 body=config+0x254u+i*OG_STANDBY_DESC;
            HALF(body+0x20u)=OG_FULL_ALLOC_H;
            HALF(body+0x24u)=OG_FULL_H;
        }
    }
}
