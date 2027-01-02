/* SPDX-License-Identifier: MIT */
#include "movie_capture.h"
#include "frame_producers.h"
#include "inline_call.h"

static z72_u32 modes;

static z72_u32 conflicts(enum z72_movie_mode mode)
{
    const z72_u32 recorders=Z72_MOVIE_RAW|Z72_MOVIE_LOG3G10;
    if (mode==Z72_MOVIE_OPEN_GATE) return recorders|Z72_MOVIE_SLOW|mode;
    return Z72_MOVIE_OPEN_GATE|(mode==Z72_MOVIE_SLOW ? mode : recorders);
}

int z72_movie_mode_available(enum z72_movie_mode mode)
{
    return !(__atomic_load_n(&modes,__ATOMIC_ACQUIRE)&conflicts(mode));
}

int z72_movie_mode_claimed(enum z72_movie_mode mode)
{
    return (__atomic_load_n(&modes,__ATOMIC_ACQUIRE)&mode)!=0;
}

int z72_movie_mode_claim(enum z72_movie_mode mode)
{
    z72_u32 old=__atomic_load_n(&modes,__ATOMIC_ACQUIRE);
    do {
        if (old&conflicts(mode)) return 0;
    } while (!__atomic_compare_exchange_n(&modes,&old,old|mode,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
    return 1;
}

void z72_movie_mode_release(enum z72_movie_mode mode)
{
    __atomic_fetch_and(&modes,~(z72_u32)mode,__ATOMIC_RELEASE);
}

int z72_movie_hook_replace(z72_u32 slot,z72_u32 expected,z72_u32 replacement)
{
    volatile z72_u32 *target=z72_frame_target_slot(slot,expected);
    return target && __atomic_compare_exchange_n(target,&expected,replacement,0,
                                       __ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
}

static const struct z72_movie_log_hooks *active_log_hooks;
static z72_u32 log_hooks_installed;

static const struct z72_movie_log_hooks *current_log_hooks(void)
{
    return __atomic_load_n(&active_log_hooks,__ATOMIC_ACQUIRE);
}

static void dispatch_calibrate(const z72_u32 *args,z72_u32 *out)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) c->calibrate(args,out);
    else ((void (*)(const z72_u32 *,z72_u32 *))0x102741e1u)(args,out);
}

static __attribute__((used,noinline)) void dispatch_submit(z72_u32 graph,z72_u32 config,z72_u32 work)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) c->submit(graph,config,work);
    else ((void (*)(z72_u32,z72_u32))0x102bdc21u)(graph,config);
}

static __attribute__((naked)) void dispatch_update_call(void)
{
    __asm__ volatile("mov r2, r6\n b dispatch_submit\n");
}

static void dispatch_upload(z72_u32 engine,z72_u32 table)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) c->upload(engine,table);
    else ((void (*)(z72_u32,z72_u32))0x102e572bu)(engine,table);
}

static void dispatch_configure_writer(z72_u32 config,z72_u32 params)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) c->configure_writer(config,params);
    else ((void (*)(z72_u32,z72_u32))0x102be8a1u)(config,params);
}

static z72_u32 dispatch_wait_stop(z72_u32 event,z72_u32 mask,z72_u32 result,z72_u32 timeout)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) return c->wait_stop(event,mask,result,timeout);
    return ((z72_u32 (*)(z72_u32,z72_u32,z72_u32,z72_u32))0x10361193u)(event,mask,result,timeout);
}

static void dispatch_build_graph(z72_u32 config)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) c->build_graph(config);
    else ((void (*)(z72_u32))0x102bbd8du)(config);
}

static z72_u32 dispatch_refresh_writer(z72_u32 work,z72_u32 count,z72_u32 config)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) return c->refresh_writer(work,count,config);
    return ((z72_u32 (*)(z72_u32,z72_u32,z72_u32))0x1026405bu)(work,count,config);
}

static __attribute__((used,noinline)) void dispatch_side_cadence(z72_u32 source,z72_u32 target,
                                                                z72_u32 count,z72_u32 pool,z72_u32 work)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) c->side_cadence(source,target,count,pool,work);
    else ((void (*)(z72_u32,z72_u32,z72_u32,z72_u32))0x10265355u)(source,target,count,pool);
}

static __attribute__((naked)) void dispatch_side_cadence_call(void)
{
    __asm__ volatile("push {r4,lr}\n sub sp,#8\n str r4,[sp]\n bl dispatch_side_cadence\n add sp,#8\n pop {r4,pc}\n");
}

static z72_u32 dispatch_red_rec_frame(void)
{
    const struct z72_movie_log_hooks *c=current_log_hooks();
    if (c) return c->red_rec_frame();
    return ((z72_u32 (*)(void))0x1055dad9u)();
}

static const struct {
    struct z72_inline_site site;
    z72_u32 target;
} shared_log_hooks[]={
    {{0x10274550u,0xfe46f7ffu,0x46294632u,0x100ff810u},(z72_u32)dispatch_calibrate},
    {{0x1026916au,0xfd59f054u,0xb1206d68u,0x100ff818u},(z72_u32)dispatch_update_call},
    {{0x102e4cb0u,0xfd3bf000u,0xb18e6e2eu,0x100ff820u},(z72_u32)dispatch_upload},
    {{0x102c0b3au,0xfeb1f7fdu,0x46284621u,0x100ff828u},(z72_u32)dispatch_configure_writer},
    {{0x1026506eu,0xf890f0fcu,0x48f74606u,0x100ff830u},(z72_u32)dispatch_wait_stop},
    {{0x102bc24cu,0xfd9ef7ffu,0x221449d3u,0x100ff838u},(z72_u32)dispatch_build_graph},
    {{0x10268d1cu,0xf99df7fbu,0xf898b1e8u,0x100ff840u},(z72_u32)dispatch_refresh_writer},
    {{0x10265768u,0xfdf4f7ffu,0x30504854u,0x100ff848u},(z72_u32)dispatch_side_cadence_call},
    {{0x1026592cu,0xfd12f7ffu,0xf0fb48f2u,0x100ff850u},(z72_u32)dispatch_side_cadence_call},
    {{0x105534eau,0xfaf5f00au,0x2401b900u,0x100ff858u},(z72_u32)dispatch_red_rec_frame},
    {{0x105534feu,0xfaebf00au,0x031bf886u,0x100ff860u},(z72_u32)dispatch_red_rec_frame}
};

int z72_movie_log_hooks_uninstall(const struct z72_movie_log_hooks *client)
{
    const struct z72_movie_log_hooks *owner=current_log_hooks();
    if (!client) return 0;
    if (!owner && !log_hooks_installed) return 1;
    if (owner!=client) return 0;
    while (log_hooks_installed) {
        const z72_u32 i=log_hooks_installed-1u;
        if (z72_inline_call_restore(&shared_log_hooks[i].site,shared_log_hooks[i].target)!=Z72_INLINE_READY)
            break;
        --log_hooks_installed;
    }
    if (log_hooks_installed) return 0;
    __atomic_store_n(&active_log_hooks,(const struct z72_movie_log_hooks *)0,__ATOMIC_RELEASE);
    return 1;
}

int z72_movie_log_hooks_install(const struct z72_movie_log_hooks *client)
{
    const struct z72_movie_log_hooks *empty=0;
    if (!client || !__atomic_compare_exchange_n(&active_log_hooks,&empty,client,0,
                                                __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return 0;
    for (z72_u32 i=0;i<sizeof(shared_log_hooks)/sizeof(*shared_log_hooks);++i) {
        if (z72_inline_call_install(&shared_log_hooks[i].site,shared_log_hooks[i].target)!=Z72_INLINE_READY) {
            z72_movie_log_hooks_uninstall(client);
            return 0;
        }
        ++log_hooks_installed;
    }
    return 1;
}
