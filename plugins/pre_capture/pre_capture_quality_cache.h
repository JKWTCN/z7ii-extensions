/* SPDX-License-Identifier: MIT */
/* A capture job owns one exposure, with one or two native file outputs. */
static void quality_select(void)
{
    quality_setting=pre_capture_format();
    quality_mask=quality_setting==0 ? 3u : quality_setting==1 ? 2u : 1u;
    quality_files=quality_setting==0 ? 2u : 1u;
}
static z72_u32 quality_source(z72_u32 request,z72_u32 *stem)
{
    if (!pre_capture_ram(request,0x4bdc)) return 0;
    z72_u32 owner=WORD(request+12);
    if (!pre_capture_ram(owner,0x4f8)) return 0;
    z72_u32 context=WORD(owner+0x4f4);
    if (!pre_capture_ram(context,0x3400)) return 0;
    z72_u32 target=BYTE(context+0x27fa);
    z72_u32 group=owner+((target==1 || target==2) ? 0x2c : 0x10);
    if (WORD(group)!=1 || WORD(group+4)!=quality_files) return 0;
    z72_u32 mask=0,base=0;
    for (z72_u32 i=0;i<quality_files;++i) {
        z72_u32 id=WORD(group+8+4*i),type=id&15u;
        z72_u32 valid=(target==1 || target==2) ?
            ((id>>29)==2 && CALL(0x1050951fu,z72_u32,z72_u32)(id)) :
            CALL(0x105094e5u,z72_u32,z72_u32)(id);
        if (type>1 || !valid || (mask&(1u<<type)) ||
            (i && (id&~15u)!=base)) return 0;
        base=id&~15u; mask|=1u<<type;
    }
    if (mask!=quality_mask) return 0;
    *stem=base; return mask;
}
static z72_u32 quality_begin(z72_u32 index,z72_u32 request,z72_u32 id)
{
    z72_u32 stem=0,mask=quality_source(request,&stem),type=id&15u;
    if (!mask || type>1 || !(mask&(1u<<type)) || (id&~15u)!=stem ||
        (quality_received[index]&(1u<<type)) ||
        (quality_expected[index] && (quality_expected[index]!=mask || quality_stem[index]!=(id&~15u)))) {
        return 0;
    }
    quality_expected[index]=mask; quality_stem[index]=id&~15u; return 1;
}
/* Called after this file's real native cleanup/ACK. Only the last member can
 * retire the exposure; a partial pair never becomes a savable pre-frame. */
static z72_u32 quality_finish(z72_u32 index,z72_u32 type,z72_u32 result)
{
    quality_result[index]|=result;
    quality_received[index]|=1u<<type;
    if (quality_received[index]!=quality_expected[index]) return 0;
    if (!ring_enter()) return 1;
    z72_u32 mask=0,order=jobs[index].order;
    for (z72_u32 i=0;i<RING_SLOTS;++i)
        if (ring[i].state==2 && ring[i].order==order) mask|=1u<<quality_type[i];
    if (!quality_result[index] && mask==quality_expected[index]) {
        for (z72_u32 i=0;i<RING_SLOTS;++i)
            if (ring[i].state==2 && ring[i].order==order) quality_complete[i]=1;
    }
    ring_leave();
    return 1;
}
