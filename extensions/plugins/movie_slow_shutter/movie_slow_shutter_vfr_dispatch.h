/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_SLOW_SHUTTER_VFR_DISPATCH_H
#define Z72_MOVIE_SLOW_SHUTTER_VFR_DISPATCH_H

enum {
    VFR_CODEC_SLOT=0xb1d41b2cu, VFR_CODEC_NATIVE=0x1075bb95u,
    VFR_AUDIO_NATIVE=0x104a5aa3u,
    VFR_CODEC_BASE=0x104a1b0eu, VFR_CODEC_BYTES=0xd96u,
    VFR_CODEC_ENTRY=0x104a25cau-VFR_CODEC_BASE,
    VFR_REC_BASE=0x1048576cu, VFR_REC_BYTES=0xd54u,
    VFR_REC_ENTRY=0x10485e76u-VFR_REC_BASE
};

struct vfr_call {
    u32 offset, target, tail;
};

static const struct vfr_call vfr_codec_calls[]={
    {0x120u,0x10361035u,0u}, {0x294u,0x103d5919u,0u}, {0x2aau,0x103d58fbu,0u},
    {0x2cau,0x103d5919u,0u}, {0x2d8u,0x103d58fbu,0u}, {0x306u,0x103606e5u,0u},
    {0x388u,0x104d7121u,0u}, {0x3a0u,0x105a85b9u,0u}, {0x3d2u,0x104d7167u,0u},
    {0x3e8u,0x104d7167u,0u}, {0x402u,0x103606e5u,0u}, {0x480u,0x103606e5u,1u},
    {0x494u,0x103d5919u,0u}, {0x4a4u,0x103d58fbu,0u}, {0x4e0u,0x10360f44u,0u},
    {0x52au,0x10361035u,0u}, {0x586u,0x103606e5u,0u}, {0x594u,0x103610cdu,1u},
    {0x5eeu,0x105a872fu,0u}, {0x654u,0x103d5919u,0u}, {0x660u,0x103d58fbu,0u},
    {0x67au,0x105a865fu,0u}, {0x6a4u,0x103880e5u,0u}, {0x6bau,0x104b8da9u,0u},
    {0x6c6u,0x104b8ec3u,0u}, {0x6d4u,0x105a872fu,0u}, {0x724u,0x103d5919u,0u},
    {0x730u,0x103d58fbu,0u}, {0x746u,0x104b8ffdu,0u}, {0x758u,0x105a881fu,0u},
    {0x778u,0x103d5919u,0u}, {0x78cu,0x103d58fbu,0u}, {0x7acu,0x104b9099u,0u},
    {0x7b4u,0x104b90cfu,0u}, {0x7bcu,0x104b9025u,0u}, {0x7c4u,0x104b8df3u,0u},
    {0x7ccu,0x104d7167u,0u}, {0x7d4u,0x104d7167u,0u}, {0x7dau,0x103bf225u,0u},
    {0x7e2u,0x104a18f9u,1u}, {0x81au,0x103606e5u,0u}, {0x84cu,0x10360f44u,0u},
    {0x854u,0x104b9e45u,0u}, {0x860u,0x103606e5u,1u}, {0x866u,0x103bf225u,0u},
    {0x94au,0x104b90efu,0u}, {0x95cu,0x103606e5u,0u}, {0x9aau,0x104b93d7u,0u},
    {0x9b4u,0x103606e5u,0u}, {0x9c8u,0x105a8509u,0u}, {0x9d2u,0x103606e5u,0u},
    {0x9e2u,0x105a8509u,0u}, {0x9f0u,0x103606e5u,0u}, {0xa2au,0x105a8457u,0u},
    {0xa34u,0x103606e5u,0u}, {0xa52u,0x105a8457u,0u}, {0xa5cu,0x103606e5u,0u},
    {0xae6u,0x103610cdu,0u}, {0xb06u,0x105a8787u,0u}, {0xb12u,0x103bf215u,0u},
    {0xb3cu,0x104b8d0fu,0u}, {0xb44u,0x103bf225u,0u}, {0xb4eu,0x103606e5u,0u},
    {0xb76u,0x103610cdu,0u}, {0xb9eu,0x103610cdu,0u}, {0xbd4u,0x103610cdu,0u},
    {0xbf8u,0x103610cdu,0u}, {0xd22u,0x10361035u,0u}, {0xd5au,0x10360f44u,0u},
    {0xd6cu,0x10361035u,0u},
};

static const struct vfr_call vfr_rec_calls[]={
    {0x0bau,0x104a28adu,0u}, {0x2f6u,0x104858bfu,0u}, {0x302u,0x10485321u,0u},
    {0x308u,0x1048583fu,0u}, {0x72au,0x10485cb5u,0u}, {0x738u,0x103610cdu,0u},
    {0x752u,0x103610cdu,0u}, {0x77eu,0x104a28b5u,0u}, {0x782u,0x105ab4bbu,0u},
    {0x78eu,0x10550d43u,0u}, {0x79au,0x10550d43u,0u}, {0x7aeu,0x103dc539u,0u},
    {0x7b8u,0x10485a9du,0u}, {0x7c6u,0x103610cdu,0u}, {0x880u,0x10486453u,0u},
    {0x89cu,0x104852f1u,0u}, {0x8b2u,0x104a28b9u,0u}, {0x8c2u,0x10485391u,0u},
    {0x90au,0x1055090bu,0u}, {0x918u,0x103610cdu,0u}, {0x948u,0x10485321u,0u},
};

static _Alignas(64) unsigned char vfr_codec_code[2u+VFR_CODEC_BYTES+8u*(sizeof(vfr_codec_calls)/sizeof(*vfr_codec_calls))];
static _Alignas(64) unsigned char vfr_rec_code[VFR_REC_BYTES+8u*(sizeof(vfr_rec_calls)/sizeof(*vfr_rec_calls))];

static void vfr_relocate(u32 base,u32 stub,const struct vfr_call *calls,u32 count,u32 clock)
{
    for (u32 i=0;i<count;++i,stub+=8u) {
        const u32 site=base+calls[i].offset;
        const u32 target=calls[i].target;
        write_call(site,stub,target==0x1048583fu ? clock : target);
        if (calls[i].tail) *(volatile unsigned short *)(site+2u)^=0x4000u;
    }
}

static int vfr_build_dispatch(u32 clock)
{
    unsigned char *codec=vfr_codec_code+2u;
    if (copy_code(codec,VFR_CODEC_BASE,VFR_CODEC_BYTES,0x798e1742u) ||
        copy_code(vfr_rec_code,VFR_REC_BASE,VFR_REC_BYTES,0xa7b70316u)) return 0;

    const struct {u32 address; unsigned short insn;} edits[]={
        {0x104a1dbcu,0x2c01u}, {0x104a1e1au,0x2f01u}, {0x104a1e28u,0xbf00u},
        {0x104a1e8eu,0x2201u}, {0x104a1f38u,0x1c40u}, {0x104a20e6u,0x1c40u},
        {0x104a2132u,0x1c40u}, {0x104a215au,0x1c40u},
        /* The stock close path rounds a compressed tail down to multiples
         * of three. Submit every completed sample in the final bundle. */
        {0x104a27ecu,0x2801u}, {0x104a27f0u,0xbf00u}, {0x104a27f2u,0xbf00u},
        {0x104a27f4u,0xbf00u}, {0x104a27fcu,0xbf00u}, {0x104a27feu,0xbf00u}
    };
    /* Change lane input count. Keep the stock live compressed-output bundles. */
    for (u32 i=0;i<sizeof(edits)/sizeof(*edits);++i)
        *(unsigned short *)(codec+edits[i].address-VFR_CODEC_BASE)=edits[i].insn;

    /* Use the elapsed recording time published by vfr_rec_clock for the
     * one-second drain gate. The per-file count assumes nominal cadence. */
    unsigned short *drain_clock=(unsigned short *)(vfr_rec_code+0x104857bau-VFR_REC_BASE);
    drain_clock[0]=0xf8d1u;
    drain_clock[1]=0xc00cu; /* ldr.w ip,[r1,#0xc] */
    /* The drain still checks produced versus submitted samples before this branch. */
    *(unsigned short *)(vfr_rec_code+0x104857dcu-VFR_REC_BASE)=0xe00bu;
    vfr_relocate((u32)codec,(u32)codec+VFR_CODEC_BYTES,vfr_codec_calls,
                 sizeof(vfr_codec_calls)/sizeof(*vfr_codec_calls),0u);
    vfr_relocate((u32)vfr_rec_code,(u32)vfr_rec_code+VFR_REC_BYTES,vfr_rec_calls,
                 sizeof(vfr_rec_calls)/sizeof(*vfr_rec_calls),clock);
    clean_code(vfr_codec_code,sizeof(vfr_codec_code));
    clean_code(vfr_rec_code,sizeof(vfr_rec_code));
    sync_code();
    return 1;
}

#endif
