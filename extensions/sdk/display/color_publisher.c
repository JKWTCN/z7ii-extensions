/* SPDX-License-Identifier: MIT */
#include "color_publisher.h"
#include "display_state.h"
typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
/* Both workers and the two running-update upload helpers share this entry.
 * All bindings/guards are from flexible_color/render.c at upstream 3fa532f.
 * The checked island shares code-cache padding with the f2 island. */
static const struct z72_inline_site publisher={
    .site=0x102e49feu,.original=0x41f0e92du,.continuation=0x4604460du,.island=0x100fffc8u
};
static u32 mutex[2],prepared,installed,installing,mutex_ready;
static z72_color_processor process;
static z72_color_filter filter;

static u32 hash(u32 address,u32 bytes)
{
    const volatile unsigned char *p=(const void *)address;
    u32 value=2166136261u;
    for (u32 i=0;i<bytes;++i) value=(value^p[i])*16777619u;
    return value;
}

int z72_color_publisher_prepare(void)
{
    if (prepared) return prepared==1;
    if (hash(publisher.site,1372)!=0x4e0c5884u ||
        hash(0x103d58d0u,140)!=0x555f2eddu || hash(0x103d1e5cu,58)!=0x3099b367u) {
        prepared=2;
        return 0;
    }
    prepared=1;
    return 1;
}

int z72_color_photo_mode(void)
{
    u32 mode=BYTE(0xb2018820u);
    return !WORD(0xb25519b8u) && (mode<5u || mode>7u);
}

int z72_color_photo_ready(void)
{
    u32 menu=BYTE(0xb1824f0cu),playback=BYTE(0xb1828174u),op=BYTE(0xb202be70u);
    return z72_color_photo_mode() && !BYTE(0xb1821b18u) && WORD(0xb202f728u)==0xb1821b1cu &&
        !WORD(0xb181dabcu) && (menu<1 || menu>3) && (playback<1 || playback>3) &&
        (op==0 || op==2 || op==5) && !BYTE(0xb202be70u+0x1a6u) &&
        (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u) && WORD(0xb238d45cu);
}

__attribute__((naked,noinline,aligned(4)))
static u32 native(u32 handle __attribute__((unused)),const u32 *root __attribute__((unused)),
                  u32 a __attribute__((unused)),u32 b __attribute__((unused)))
{
    __asm__ volatile("push.w {r4-r8,lr}\n ldr.w pc,[pc,#0]\n .word 0x102e4a03");
}

u32 z72_color_publisher_forward(u32 handle,const u32 *root,u32 a,u32 b)
{
    CALL(0x103d5919u,void,u32 *)(mutex);
    z72_color_filter callback=__atomic_load_n(&filter,__ATOMIC_ACQUIRE);
    const u32 *forward=callback ? callback(handle,root) : root;
    u32 result=native(handle,forward,a,b);
    CALL(0x103d58fbu,void,u32 *)(mutex);
    return result;
}

void z72_color_publisher_rgb(u32 handle,const u32 *pointers,const void *matrix)
{
    /* Flexible Color's preset-to-preset fast path bypasses the root entry.
     * Supply its cached native matrix so the same filter can validate 65 nodes. */
    u32 root[53]={0};
    _Alignas(4) unsigned char aligned_matrix[176];
    /* The cached byte array in z72_style_state is not word-aligned. */
    for (u32 i=0;i<sizeof(aligned_matrix);++i) aligned_matrix[i]=((const unsigned char *)matrix)[i];
    root[21]=(u32)aligned_matrix;root[25]=(u32)pointers;
    CALL(0x103d5919u,void,u32 *)(mutex);
    z72_color_filter callback=__atomic_load_n(&filter,__ATOMIC_ACQUIRE);
    const u32 *forward=callback ? callback(handle,root) : root;
    CALL(0x102e56c9u,void,u32,const u32 *)(handle,(const u32 *)forward[25]);
    CALL(0x103d58fbu,void,u32 *)(mutex);
}

static u32 dispatch(u32 handle,const u32 *root,u32 a,u32 b)
{
    z72_color_processor callback=__atomic_load_n(&process,__ATOMIC_ACQUIRE);
    return callback ? callback(handle,root,a,b) : z72_color_publisher_forward(handle,root,a,b);
}

enum z72_inline_result z72_color_publisher_install(void)
{
    if (prepared!=1) return Z72_INLINE_MISMATCH;
    if (__atomic_load_n(&installed,__ATOMIC_ACQUIRE)) return Z72_INLINE_READY;
    if (__atomic_exchange_n(&installing,1,__ATOMIC_ACQUIRE)) return Z72_INLINE_BUSY;
    /* Preflight must not allocate a native resource into an image which the
     * host could discard after another feature refuses startup. Install is
     * reached only by the resident live-view GUI/task path. */
    if (!mutex_ready) {
        CALL(0x103d58d1u,void,u32 *)(mutex);
        mutex_ready=mutex[0] && (int)mutex[0]>0 && mutex[1]==0xffffffffu ? 1u : 2u;
    }
    enum z72_inline_result result=mutex_ready==1 ?
        z72_inline_entry_install(&publisher,(u32)dispatch) : Z72_INLINE_MISMATCH;
    if (result==Z72_INLINE_READY) __atomic_store_n(&installed,1,__ATOMIC_RELEASE);
    __atomic_store_n(&installing,0,__ATOMIC_RELEASE);
    return result;
}

void z72_color_publisher_bind(z72_color_processor callback)
{
    __atomic_store_n(&process,callback,__ATOMIC_RELEASE);
}
void z72_color_publisher_filter(z72_color_filter callback)
{
    __atomic_store_n(&filter,callback,__ATOMIC_RELEASE);
}
