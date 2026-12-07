/* SPDX-License-Identifier: MIT */
#define Z72_OPEN_GATE_WINDOW_TRANSPORT_H

/* C 1.70 startup paths. Only selector 2 is replaced before the original
 * startup continuation. Keep the original literal pool addresses relative
 * to each copied entry. */
static _Alignas(64) u8 restart_normal[0x138], restart_alternate[0x39c];
static _Alignas(64) u8 start_normal[2+0xbe], start_alternate[2+0x322];

struct transport_call { u32 site,target; };

static void redirect_transport_calls(u32 base,u32 stubs,const struct transport_call *calls,u32 count)
{
    for (u32 i=0;i<count;++i,stubs+=8u)
        write_call(base+calls[i].site,stubs,calls[i].target);
}

static int build_window_transport(u32 selector)
{
    if (copy_code(restart_normal,0x102d9780u,sizeof(restart_normal),0x234b966du) ||
        copy_code(restart_alternate,0x102d9928u,sizeof(restart_alternate),0x571a4631u) ||
        copy_code(start_normal+2,0x102d93a2u,sizeof(start_normal)-2u,0xf3072b37u) ||
        copy_code(start_alternate+2,0x102d9596u,sizeof(start_alternate)-2u,0xc43e9f2du))
        return 0;

    const u32 normal=(u32)(start_normal+2)-0x102d93a2u;
    const struct transport_call normal_start[]={
        {0x102d93a8u,0x102d6c65u},{0x102d93c8u,0x10371705u},{0x102d93d0u,0x103610d3u},
        {0x102d93d6u,0x10371a29u},{0x102d93dcu,0x102fe72bu},{0x102d93e8u,selector}
    };
    write_stub(normal+0x102d93ecu,0x102d93edu);
    redirect_transport_calls(normal,normal+0x102d93f4u,normal_start,
                             sizeof(normal_start)/sizeof(normal_start[0]));

    const u32 alternate=(u32)(start_alternate+2)-0x102d9596u;
    const struct transport_call alternate_start[]={
        {0x102d959cu,0x102d6c65u},{0x102d95a6u,0x102ff52fu},{0x102d95c8u,0x10371705u},
        {0x102d95d0u,0x103610d3u},{0x102d95d6u,0x10371a29u},{0x102d95dcu,0x102fe72bu},
        {0x102d95eau,selector}
    };
    /* The next native instruction is at a halfword-aligned address. The
     * local 16-bit branch keeps LR and leads to a word-aligned stub. */
    HALF(alternate+0x102d95eeu)=0xe007u;
    write_stub(alternate+0x102d9600u,0x102d95efu);
    redirect_transport_calls(alternate,alternate+0x102d9608u,alternate_start,
                             sizeof(alternate_start)/sizeof(alternate_start[0]));

    const u32 normal_entry=(u32)restart_normal-0x102d9780u;
    const struct transport_call normal_restart[]={
        {0x102d978au,0x103610d3u},{0x102d9792u,0x10305bf5u},{0x102d979au,0x10305c61u},
        {0x102d97a2u,0x10304e3du},{0x102d97acu,0x1030520bu},{0x102d97b8u,0x103057adu},
        {0x102d97c2u,0x102d77d9u},{0x102d97c8u,0x102d77adu},
        {0x102d97ceu,(u32)(start_alternate+2)|1u},{0x102d97d4u,(u32)(start_normal+2)|1u},
        {0x102d97e0u,0x10304a5fu},{0x102d97ecu,0x10304a71u}
    };
    redirect_transport_calls(normal_entry,normal_entry+0x102d9800u,normal_restart,
                             sizeof(normal_restart)/sizeof(normal_restart[0]));

    const u32 alternate_entry=(u32)restart_alternate-0x102d9928u;
    const struct transport_call alternate_restart[]={
        {0x102d9930u,0x103610d3u},{0x102d993cu,0x102d77d9u},{0x102d9942u,0x102d77adu},
        {0x102d994cu,0x102da813u},{0x102d9956u,0x10305bf5u},{0x102d995eu,0x10305c61u},
        {0x102d9966u,0x10304e3du},{0x102d9970u,0x1030520bu},{0x102d997au,0x103057adu},
        {0x102d9982u,(u32)(start_alternate+2)|1u},{0x102d998eu,0x10304a5fu},{0x102d999au,0x10304a71u}
    };
    redirect_transport_calls(alternate_entry,alternate_entry+0x102d99acu,alternate_restart,
                             sizeof(alternate_restart)/sizeof(alternate_restart[0]));
    clean_code(restart_normal,sizeof(restart_normal));
    clean_code(restart_alternate,sizeof(restart_alternate));
    clean_code(start_normal,sizeof(start_normal));
    clean_code(start_alternate,sizeof(start_alternate));
    sync_code();
    return 1;
}
