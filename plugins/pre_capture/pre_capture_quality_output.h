/* SPDX-License-Identifier: MIT */
/* Native master RAM writer transcription, up to two files per exposure. */
static void quality_file_dispatch(z72_u32 flags)
{
    if (!(flags&1u) || !LOAD(in_flight) || fallback[7]==CARD_SHOT) {
        CALL(FILE_NATIVE,void,z72_u32)(flags); return;
    }
    z72_u32 request=WORD(FILE_STATE+0x30),owner=0,context=0,reject=0,count=0,stem=0;
    ++file_observed[0]; file_observed[1]=flags; file_observed[2]=request;
    if (pre_capture_ram(request,0x4bdc)) {
        owner=WORD(request+12); count=WORD(request+0x360);
        file_observed[5]=WORD(request+4); file_observed[9]=count;
        if (WORD(request+4)) reject|=8;
        if (count!=quality_files) reject|=128;
    } else reject|=1;
    if (pre_capture_ram(owner,0x4f8)) {
        context=WORD(owner+0x4f4); file_observed[8]=WORD(owner+0x41c);
        if (!file_observed[8]) reject|=64;
    } else reject|=2;
    if (pre_capture_ram(context,0x3400)) {
        file_observed[6]=BYTE(context+0xe7); file_observed[7]=BYTE(context+0x27fa);
        if (file_observed[6]) reject|=16;
        if (file_observed[7]!=1 && file_observed[7]!=2) reject|=32;
    } else reject|=4;
    file_observed[3]=owner; file_observed[4]=context;
    if (!reject && !quality_source(request,&stem)) reject|=256;
    z72_u32 mask=0,source_stem=0;
    if (!reject) for (z72_u32 n=1;n<=count;++n) {
        z72_u32 record=request+0x2b0+n*0xb8+0x58,id=WORD(record),type=id&15u;
        if (type>1 || (id>>29)!=2 || (n>1 && (id&~15u)!=source_stem) ||
            (mask&(1u<<type))) { reject|=256; break; }
        source_stem=id&~15u;
        mask|=1u<<type;
    }
    if (!reject && mask!=quality_mask) reject|=256;
    file_observed[10]=reject;
    if (reject) { CALL(FILE_NATIVE,void,z72_u32)(flags); return; }
    batch_track(0,request);
    z72_u32 claim=batch_claim(request);
    if (!claim) { CALL(FILE_NATIVE,void,z72_u32)(flags); return; }
    z72_u32 result=0;
    while (count) {
        z72_u32 entry=request+0x2b0+count*0xb8,record=entry+0x58;
        z72_u32 id=WORD(record),format=id&15u,one=3;
        file_format=format; native_request=request; ++file_calls; timing[4]=tick();
        if (quality_begin(claim-1,request,id) && !BYTE(FILE_STATE+1)) {
            checks[1]=WORD(record+0x34); WORD(record+0x34)=0;
            CALL(0x104ef19bu,void,z72_u32,z72_u32)(format,record);
            one=export_frame(record,format,&jobs[claim-1]);
        } else CALL(0x104eeb87u,z72_u32,z72_u32)(id);
        BYTE(entry+0xb4)=(unsigned char)one;
        if (one) WORD(request+0x4bb4)=0;
        z72_u32 lease=owner+0x42c+count*4;
        CALL(0x1030d9a5u,void,z72_u32,z72_u32)(WORD(lease),0xe);
        WORD(lease)=0; WORD(request+0x360)=--count;
        quality_finish(claim-1,format,one); result|=one;
    }
    STORE(jobs[claim-1].claimed,2);
    if (CALL(0x105095d9u,z72_u32,z72_u32)(WORD(owner+0x34))!=6) {
        CALL(WORD(FILE_STATE+0x14),void,z72_u32,z72_u32)(0x041b0002u,1);
        WORD(request+0x78)|=4;
    }
    CALL(0x103610cdu,void,z72_u32,z72_u32)(FILE_STATE+0x28,1);
    finish_frame(result);
    if (flags&~1u) CALL(FILE_NATIVE,void,z72_u32)(flags&~1u);
}
