/* SPDX-License-Identifier: MIT */
/* Nikon supplies the destination order, medium and physical file IDs. */
static z72_u32 body_queue_ids(const volatile z72_u32 *group,z72_u32 *files,z72_u32 *count)
{
    z72_u32 groups=group[0],media_mask=0,route=0,n=0;
    if (!groups || groups>2) return 0;
    for (z72_u32 g=0;g<groups;++g) {
        const volatile z72_u32 *entry=group+1+3*g;
        z72_u32 entries=entry[0],first=entry[1],media=first>>29,types=0;
        if (!entries || entries>2 || media>1 || (media_mask&(1u<<media))) return 0;
        media_mask|=1u<<media;
        for (z72_u32 i=0;i<entries;++i) {
            z72_u32 id=entry[1+i],type=id&15u;
            if (type>1 || (types&(1u<<type)) || (id&~15u)!=(first&~15u)) return 0;
            types|=1u<<type;
            route|=(1u+2u*media+type)<<(3*n);
            if (files) files[n]=id;
            ++n;
        }
    }
    if (count) *count=n;
    return route;
}
static z72_u32 body_queue_route(z72_u32 format,z72_u32 *count)
{
    _Alignas(8) z72_u32 plan[10]={1},ids[7]={0};
    if (format==0) { plan[0]=2; plan[6]=1; }
    else if (format==1) plan[2]=1;
    else if (format!=3) return 0;
    if (CALL(0x10496bb5u,z72_u32,const void *,void *,void *)(plan,0,ids)!=SDK_OK) return 0;
    return body_queue_ids(ids,0,count);
}
