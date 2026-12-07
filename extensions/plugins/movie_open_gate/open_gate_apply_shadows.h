/* SPDX-License-Identifier: MIT */
#include "code_copy.h"

/* C 1.70, relocated continuations of the existing capture setup. */
enum { PREP_SIZE=0x3ac, INPUT_SIZE=0x1b8, RECEIVER_SIZE=0x12c };
static const struct { u32 site, target; } prepare_calls[]={
    {0x10232052u,0x10231fc7u},{0x10232098u,0x10231c71u},
    {0x10232100u,0x1022fc1bu},{0x10232108u,0x1023b00fu},
    {0x10232112u,0x1022fc1bu},{0x1023211eu,0x10360f2fu},
    {0x10232126u,0x1023005du},{0x1023213cu,0x1023adbbu},
    {0x1023214cu,0x10360f13u}
};
static const struct { u32 site, target; } input_calls[]={
    {0x1023abc4u,0x10361035u},{0x1023abd0u,0x10360f44u},
    {0x1023abfau,0x1020c01bu},{0x1023ac02u,0x1023aaffu},
    {0x1023ac16u,0x10361035u},{0x1023ac22u,0x10360f44u},
    {0x1023ac2au,0x1020c01bu},{0x1023ac3eu,0x1020c3c1u},
    {0x1023ac44u,0x1020c3c1u},{0x1023ac56u,0x10361035u},
    {0x1023ac62u,0x10360f44u},{0x1023ac6cu,0x1020c01bu},
    {0x1023ac70u,0x1023ca01u},{0x1023ac76u,0x1023a985u},
    {0x1023ac7cu,0x1020c649u},{0x1023ac8cu,0x1023c999u},
    {0x1023aca6u,0x1023c917u},{0x1023acbeu,0x10361035u},
    {0x1023accau,0x10360f44u},{0x1023ace0u,0x1020c01bu},
    {0x1023ace8u,0x10239e37u},{0x1023acf0u,0x10239dc7u},
    {0x1023acf6u,0x1020c07fu},{0x1023ad04u,0x10238877u},
    {0x1023ad1au,0x1023c8afu},{0x1023ad34u,0x102396e9u},
    {0x1023ad54u,0x1020c043u}
};
static const struct { u32 site, target; } receiver_calls[]={
    {0x1023a9e6u,0x10361035u},{0x1023a9eeu,0x10361035u},{0x1023aa30u,0x1023ca67u},
    {0x1023aa3cu,0x10360f44u},{0x1023aa4eu,0x102da625u},{0x1023aa72u,0x103c5cf1u},
    {0x1023aab4u,0x10360f44u},{0x1023aadeu,0x1020c3edu},{0x1023aae6u,0x1020c3fbu},
    {0x1023aaecu,0x1020c407u},{0x1023aaf2u,0x1020c411u}
};

static _Alignas(64) unsigned char prepare_code[PREP_SIZE+sizeof(prepare_calls)+8];
static _Alignas(64) unsigned char input_code[4+INPUT_SIZE+sizeof(input_calls)+24];
static _Alignas(64) unsigned char receiver_code[4+RECEIVER_SIZE+sizeof(receiver_calls)+16];
static int build_capture_shadows(u32 input,u32 raster,u32 front_table,u32 scaler_table)
{
    if (copy_code(prepare_code,0x10232040u,PREP_SIZE,0x67abddc5u) ||
        copy_code(input_code+2,0x1023abaau,INPUT_SIZE,0x07316241u) ||
        copy_code(receiver_code+2,0x1023a9d2u,RECEIVER_SIZE,0xef11e30fu)) return 0;
    u32 base=(u32)prepare_code-0x10232040u, stub=(u32)prepare_code+PREP_SIZE;
    for (u32 i=0;i<sizeof(prepare_calls)/sizeof(prepare_calls[0]);++i,stub+=8u)
        write_call(base+prepare_calls[i].site,stub,prepare_calls[i].target);
    write_call(base+0x102320f8u,stub,input);

    base=(u32)(input_code+2)-0x1023abaau;
    stub=(u32)input_code+INPUT_SIZE+4u;
    for (u32 i=0;i<sizeof(input_calls)/sizeof(input_calls[0]);++i,stub+=8u)
        write_call(base+input_calls[i].site,stub,input_calls[i].target);
    write_call(base+0x1023ac36u,stub,(u32)(receiver_code+2)|1u);
    write_call(base+0x1023ad2cu,stub+8u,raster);
    /* The 16-bit tail branch shares an original epilogue. It must preserve LR. */
    const u32 epilogue=base+0x1023ad5cu;
    *(unsigned short *)epilogue=(unsigned short)(0xe000u|((stub+16u-epilogue-4u)>>1));
    write_stub(stub+16u,0x1023a981u);

    base=(u32)(receiver_code+2)-0x1023a9d2u;
    stub=(u32)receiver_code+RECEIVER_SIZE+4u;
    for (u32 i=0;i<sizeof(receiver_calls)/sizeof(receiver_calls[0]);++i,stub+=8u)
        write_call(base+receiver_calls[i].site,stub,receiver_calls[i].target);
    write_call(base+0x1023aa06u,stub,front_table);
    write_call(base+0x1023aa10u,stub+8u,scaler_table);
    clean_code(prepare_code,sizeof(prepare_code));
    clean_code(input_code,sizeof(input_code));
    clean_code(receiver_code,sizeof(receiver_code));
    sync_code();
    return 1;
}
