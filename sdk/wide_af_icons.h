/* SPDX-License-Identifier: MIT */
#ifndef Z72_WIDE_AF_ICONS_H
#define Z72_WIDE_AF_ICONS_H

#include "wide_af_icon_assets.h"
#include "movie_open_gate.h"

enum {
    WIDE_ICON_ATLAS=0xb18107acu, WIDE_ICON_LIMIT=0xb181079cu,
    WIDE_ICON_STOCK_ATLAS=0x110595dcu, WIDE_ICON_STOCK_COUNT=0x15e4,
#ifdef Z72_BIRD_AF
    WIDE_ICON_COUNT=9, TRACK_ICON=WIDE_ICON_STOCK_COUNT+4,
    WIDE_BIRD_ICON=WIDE_ICON_STOCK_COUNT+5, AUTO_BIRD_ICON=WIDE_ICON_STOCK_COUNT+7,
#elif defined(Z72_SUBJECT_TRACKING)
    WIDE_ICON_COUNT=5, TRACK_ICON=WIDE_ICON_STOCK_COUNT+4,
#else
    WIDE_ICON_COUNT=4,
#endif
    WIDE_ICON_I_TABLE=0xb182a174u,
    WIDE_ICON_I_ROWS=WIDE_ICON_I_TABLE+4*20+8,
    WIDE_ICON_PAINTER=0x10650bd1u
};

static const z72_u32 wide_icon_stock[3][2]={
    {0x10b7,0x10b8}, {0x159b,0x159d}, {0x159e,0x15a0}
};

#ifdef Z72_MOVIE_OPEN_GATE
_Static_assert(WIDE_ICON_STOCK_COUNT+WIDE_ICON_COUNT==Z72_OG_ICON_BASE,"Open Gate atlas placement");
static struct z72_icon_resource wide_icon_atlas[Z72_OG_ICON_BASE+Z72_OG_ICON_COUNT];
#else
static struct z72_icon_resource wide_icon_atlas[WIDE_ICON_STOCK_COUNT+WIDE_ICON_COUNT];
#endif

#ifdef Z72_SUBJECT_TRACKING
enum { TRACK_ICON_I_ROWS=WIDE_ICON_I_TABLE+7*20+8 };
static const z72_u32 tracking_stock_icons[]={0x10b1u,0x1553u,0x1555u};
#endif

static z72_u32 wide_icons_ready(void)
{
#ifdef Z72_SUBJECT_TRACKING
    for (z72_u32 i=0;i<3;++i)
        if (WORD(TRACK_ICON_I_ROWS+i*20)!=tracking_stock_icons[i]) return 0;
#endif
    /* The photo i-menu role table and its three Wide-area L variants. */
    if (WORD(0x116cb574u)!=WIDE_ICON_I_TABLE || WORD(0x116cb578u)!=10)
        return 0;
    for (z72_u32 i=0;i<3;++i)
        if (WORD(WIDE_ICON_I_ROWS+i*20)!=wide_icon_stock[i][0]) return 0;
    return 1;
}

static z72_u32 wide_icons_load(void)
{
    if (WORD(WIDE_ICON_ATLAS)==(z72_u32)wide_icon_atlas) return 1;
    if (WORD(WIDE_ICON_ATLAS)!=WIDE_ICON_STOCK_ATLAS ||
        WORD(WIDE_ICON_LIMIT)<WIDE_ICON_STOCK_COUNT+WIDE_ICON_COUNT) return 0;

    /* Register the additional masks after the native atlas has initialized.
     * Keep every stock asset ID and resource entry intact. */
    static const struct z72_icon_resource extra[WIDE_ICON_COUNT]={
        {0x100,sizeof(wide_c1_foreground),{0,0},wide_c1_foreground},
        {0x100,sizeof(wide_c1_outline),{0,0},wide_c1_outline},
        {0x100,sizeof(wide_c2_foreground),{0,0},wide_c2_foreground},
        {0x100,sizeof(wide_c2_outline),{0,0},wide_c2_outline},
#ifdef Z72_SUBJECT_TRACKING
        {0x100,sizeof(tracking_foreground),{0,0},tracking_foreground},
#endif
#ifdef Z72_BIRD_AF
        {0x100,sizeof(bird_wide_foreground),{0,0},bird_wide_foreground},
        {0x100,sizeof(bird_wide_outline),{0,0},bird_wide_outline},
        {0x100,sizeof(bird_auto_foreground),{0,0},bird_auto_foreground},
        {0x100,sizeof(bird_auto_outline),{0,0},bird_auto_outline},
#endif
    };
    typedef void (*copy_fn)(void *,const void *,z72_u32);
    copy_fn copy=(copy_fn)0x10360facu;
    copy(wide_icon_atlas,(const void *)WIDE_ICON_STOCK_ATLAS,
         WIDE_ICON_STOCK_COUNT*sizeof(wide_icon_atlas[0]));
    copy(wide_icon_atlas+WIDE_ICON_STOCK_COUNT,extra,sizeof(extra));
    __asm__ volatile("dmb sy" ::: "memory");
    WORD(WIDE_ICON_ATLAS)=(z72_u32)wide_icon_atlas;
    return 1;
}

static z72_u32 wide_icon_id(z72_u32 preset,z72_u32 outline)
{
    return WIDE_ICON_STOCK_COUNT+2*(preset-1)+outline;
}

#ifdef Z72_BIRD_AF
static z72_u32 bird_icons_loaded(void)
{
    return WORD(WIDE_ICON_ATLAS)==(z72_u32)wide_icon_atlas;
}

static z72_u32 wide_bird_icon(z72_u32 selection)
{
    return selection==Z72_CFG_BIRD_WIDE ? WIDE_BIRD_ICON : AUTO_BIRD_ICON;
}

static z72_u32 wide_bird_i_icon(z72_u32 selection)
{
    if (wide_icons_load()) return wide_bird_icon(selection);
    return selection==Z72_CFG_BIRD_WIDE ? 0x159bu : 0x1553u;
}

static void bird_icons_set(z72_u32 area)
{
    if (area && !wide_icons_load()) return;
    if (area==4) WORD(WIDE_ICON_I_ROWS+20u)=WIDE_BIRD_ICON;
    else if (WORD(WIDE_ICON_I_ROWS+20u)==WIDE_BIRD_ICON) WORD(WIDE_ICON_I_ROWS+20u)=wide_icon_stock[1][0];
    if (area==6) WORD(TRACK_ICON_I_ROWS+20u)=AUTO_BIRD_ICON;
    else if (WORD(TRACK_ICON_I_ROWS+20u)==AUTO_BIRD_ICON) WORD(TRACK_ICON_I_ROWS+20u)=tracking_stock_icons[1];
}
#endif

static void wide_icons_set(z72_u32 preset)
{
    if (preset && !wide_icons_load()) return;
    /* The root i menu consumes these rows when constructing and refreshing
     * its standard AF icon. The eleven-option picker has its own rows. */
    for (z72_u32 i=0;i<3;++i)
        WORD(WIDE_ICON_I_ROWS+i*20)=preset ? wide_icon_id(preset,0) : wide_icon_stock[i][0];
}

#ifdef Z72_SUBJECT_TRACKING
static void tracking_icons_set(z72_u32 enabled)
{
    if (enabled && !wide_icons_load()) return;
    for (z72_u32 i=0;i<3;++i)
        WORD(TRACK_ICON_I_ROWS+i*20)=enabled ? TRACK_ICON : tracking_stock_icons[i];
}
#endif
#endif
