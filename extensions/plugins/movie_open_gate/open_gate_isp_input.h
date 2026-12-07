/* SPDX-License-Identifier: MIT */

enum {
    ISP_TASK_SLOT=0xb238e678u, ISP_TASK_NATIVE=0x103cc9cbu,
    ISP_CONTEXT=0xb2363294u, ISP_COMMON_PTR=0xb238d484u, ISP_INIT_NATIVE=0x102c0431u,
    ISP_EVENT_ARM=1u<<18, ISP_EVENT_PREPARE=1u<<12,
    ISP_TASK_COPY=0x454u, ISP_GRAPH_COPY=0x6b6u
};

/* C 1.70 event bit 18 leads to the ISP and IIP graph startup. Keep both
 * native literal pools at their original offsets and redirect their calls. */
static const u32 isp_task_calls[][2]={
    {0x01au,0x10360f19u}, {0x02cu,0x10360f13u}, {0x038u,0x10266223u},
    {0x04au,0x10360f19u}, {0x058u,0x1034fb27u}, {0x062u,0x1034fb27u},
    {0x086u,0x1034faa3u}, {0x08eu,0x1034fb3bu}, {0x09au,0x10360f13u},
    {0x0aau,0x103f6a61u}, {0x0f0u,0x103f6a1bu}, {0x102u,0x103f6bb3u},
    {0x16au,0x10360f19u}, {0x19cu,0x103cc1a7u}, {0x1b2u,0x1034fb2bu},
    {0x1c8u,0x103cc1a7u}, {0x1e0u,0x10360f13u}, {0x1fcu,0x10265317u},
    {0x206u,0x103606e5u}, {0x24eu,0x102c129fu}, {0x256u,0x10360f13u},
    {0x264u,0x103dc539u}, {0x2a8u,0x102cd299u}, {0x2b2u,0x102cd299u},
    {0x2fau,0x103c566du}, {0x306u,0x103c5675u}, {0x318u,0x103c53cdu},
    {0x328u,0x103c53d1u}, {0x340u,0x10360facu}, {0x34au,0x1034fa5du},
    {0x354u,0x1034fa5du}, {0x35eu,0x1034fa5du}, {0x368u,0x1034fa5du}
};
static const u32 isp_graph_calls[][2]={
    {0x018u,0x103610d3u}, {0x022u,0x103610d3u}, {0x02cu,0x103610d3u},
    {0x0c8u,0x103a30cbu}, {0x0d0u,0x103a30cbu}, {0x0d8u,0x103a30cbu},
    {0x0e0u,0x103a30cbu}, {0x0eau,0x102ccde9u}, {0x0fcu,0x102cd30du},
    {0x114u,0x102cd299u}, {0x11eu,0x102cd299u}, {0x166u,0x10272c5du},
    {0x176u,0x10360facu}, {0x182u,0x10264899u}, {0x18eu,0x10264867u},
    {0x1eeu,0x102ccdafu}, {0x1fau,0x102ccde9u}, {0x20eu,0x102cd30du},
    {0x21eu,0x102cd299u}, {0x230u,0x102645ddu}, {0x23cu,0x1026457fu},
    {0x262u,0x102ce301u}, {0x26cu,0x102ce41du}, {0x274u,0x102ce2b5u},
    {0x29au,0x102ce41du}, {0x2aau,0x102643e3u}, {0x2b6u,0x102642edu},
    {0x2c2u,0x102bc1cfu}, {0x2ceu,0x10361193u}, {0x2d6u,0x103610d3u},
    {0x2e4u,0x102bddbdu}, {0x2f6u,0x1026405bu}, {0x302u,0x10263f99u},
    {0x324u,0x10263dbbu}, {0x332u,0x10263afdu}, {0x338u,0x10263a5bu},
    {0x344u,0x102bc1cfu}, {0x34au,0x10263151u}, {0x356u,0x10361193u},
    {0x35eu,0x103610d3u}, {0x36cu,0x102bddbdu}, {0x380u,0x10361193u},
    {0x38au,0x103610d3u}
};
static _Alignas(64) u8 isp_task_code[ISP_TASK_COPY+sizeof(isp_task_calls)+16u];
static _Alignas(64) u8 isp_graph_code[2u+ISP_GRAPH_COPY+sizeof(isp_graph_calls)+
                                     16u
];
static _Alignas(64) u32 isp_raw_shadow[RAW_SLOT_COUNT][14];
static u32 isp_prepared;

static int isp_fx_hd_capture(u32 capture)
{
    return known_ram(capture,0x2796u) && BYTE(capture)==1u && !BYTE(capture+1u) &&
        BYTE(capture+0x168au)==11u && BYTE(capture+0x4d4u)==4u &&
        BYTE(capture+0x4d5u)==1u && BYTE(capture+0x4d6u)==5u;
}

#include "open_gate_mipu.h"

static u32 isp_source_set(u32 config)
{
    u32 mask=0;
    if (WORD(config+4u)!=RAW_SLOT_COUNT) return 0;
    for (u32 i=0;i<RAW_SLOT_COUNT;++i) {
        const u32 desc=WORD(config+8u+4u*i);
        if (!stock_raster(desc,RAW_WIDTH,RAW_STRIDE,RAW_HEIGHT)) return 0;
        const u32 base=WORD(desc+0x34u);
        for (u32 slot=0;slot<RAW_SLOT_COUNT;++slot)
            if (base==z72_raw_slot_address(slot)) mask|=1u<<slot;
    }
    return mask;
}

static void isp_init_input(u32 engine,u32 config,u32 callback)
{
    if (!engine && config==ISP_CONTEXT && og_standby_window()) {
        store(&og_standby_ready,0u);
        store(&og_standby_frame,0u);
        const int prepared=og_standby_configure_isp(config,WORD(config+0x37cu),1);
        CALL(ISP_INIT_NATIVE,void,u32,u32,u32)(engine,config,callback);
        store(&og_standby_ready,prepared);
        return;
    }
    isp_prepared=1u;
    if (!engine && config==ISP_CONTEXT) {
        const u32 work=WORD(config+0x37cu);
        if (known_ram(work,0x148u) && BYTE(work+0xdu)==RAW_TYPE) {
            const u32 capture=WORD(work+0x144u);
            if (isp_fx_hd_capture(capture)) {
                isp_template_crop=BYTE(capture+0x2794u);
                if (load(&raw_kept) && load(&wide_input) && profile() && !WORD(PENDING_STOP) &&
                    WORD(FRONT_HEIGHT)==(TEST_HEIGHT<<16) && WORD(DMA_HEIGHT)==(RAW_TEST<<16) && four_slots()) {
                    if (isp_source_set(config)==(1u<<RAW_SLOT_COUNT)-1u) {
                        for (u32 i=0;i<RAW_SLOT_COUNT;++i) {
                            const u32 desc=WORD(config+8u+4u*i);
                            for (u32 j=0;j<14u;++j) isp_raw_shadow[i][j]=WORD(desc+4u*j);
                            const u32 shadow=(u32)isp_raw_shadow[i];
                            HALF(shadow+0x2au)=RAW_TEST;
                            HALF(shadow+0x2eu)=RAW_TEST;
                            WORD(config+8u+4u*i)=shadow;
                        }
                        mipu_prepare(config,capture);
                        native_pool_prepare(work);
                    }
                }
            }
        }
    }
    CALL(ISP_INIT_NATIVE,void,u32,u32,u32)(engine,config,callback);
}

static void isp_task(u32 events)
{
    const int standby=og_standby_selected() && BYTE(CAPTURE_TYPE)==OG_STANDBY_TYPE && profile() &&
        (load(&return_attempt) || geometry()==TEST_VIEW);
    if (!(events&ISP_EVENT_ARM) || (!standby && (!load(&raw_kept) || isp_prepared))) {
        CALL(ISP_TASK_NATIVE,void,u32)(events);
        return;
    }
    if (events&ISP_EVENT_PREPARE) CALL(ISP_TASK_NATIVE,void,u32)(ISP_EVENT_PREPARE);
    CALL((u32)isp_task_code|1u,void,void)();
    events&=~(ISP_EVENT_PREPARE|ISP_EVENT_ARM);
    if (events) CALL(ISP_TASK_NATIVE,void,u32)(events);
}

static int build_isp_input(void)
{
    if (copy_code(isp_task_code,0x103cc408u,ISP_TASK_COPY,0x7a72dfdbu) ||
        copy_code(isp_graph_code+2,0x10264972u,ISP_GRAPH_COPY,0xc46a76f4u)) return 0;
    const u32 task=(u32)isp_task_code, graph=(u32)(isp_graph_code+2);
    u32 stub=task+ISP_TASK_COPY;
    for (u32 i=0;i<sizeof(isp_task_calls)/sizeof(isp_task_calls[0]);++i,stub+=8u)
        write_call(task+isp_task_calls[i][0],stub,isp_task_calls[i][1]);
    write_call(task+0x15cu,stub,graph|1u);
    /* Native tail call after restoring LR. Keep B.W rather than BL. */
    write_call(task+0x27eu,stub+8u,0x103606e5u);
    HALF(task+0x280u)&=0xbfffu;

    stub=graph+ISP_GRAPH_COPY;
    for (u32 i=0;i<sizeof(isp_graph_calls)/sizeof(isp_graph_calls[0]);++i,stub+=8u)
        write_call(graph+isp_graph_calls[i][0],stub,isp_graph_calls[i][1]);
    write_call(graph+0x30eu,stub,(u32)isp_init_input);
    write_call(graph+0x324u,stub+8u,(u32)mipu_copy_banks);
    if (!build_mipu_submit()) return 0;
    clean_code(isp_task_code,sizeof(isp_task_code));
    clean_code(isp_graph_code,sizeof(isp_graph_code));
    sync_code();
    return 1;
}
