/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_SETTINGS_H
#define Z72_BIRD_SETTINGS_H

#include "config.h"
#include "extension_settings.h"

#define Z72_CFG_BIRD_WIDE 4u
#define Z72_CFG_BIRD_AUTO 5u
#define Z72_CFG_BIRD_SUBJECT 3u
enum { BIRD_MODE_MASK=7u, BIRD_PRESET_SHIFT=3, BIRD_SHORTCUT_SHIFT=5 };

/* The mode and C1/C2 bird flags are followed by two bits per AF shortcut. */
static z72_u32 bird_settings;

static int bird_settings_valid(z72_u32 value)
{
    z72_u32 mode=value&BIRD_MODE_MASK;
    if ((value>>(BIRD_SHORTCUT_SHIFT+2u*Z72_AF_SHORTCUT_BUTTONS)) ||
        (mode && mode!=Z72_CFG_BIRD_WIDE && mode!=Z72_CFG_BIRD_AUTO)) return 0;
    for (z72_u32 i=0;i<Z72_AF_SHORTCUT_BUTTONS;++i)
        if (((value>>(BIRD_SHORTCUT_SHIFT+2u*i))&3u)==3u) return 0;
    return 1;
}

static struct extension_settings_file bird_settings_file={
    "B:\\EXTENSIONS\\BIRD.CFG","B:\\EXTENSIONS\\BIRD.TMP","B:\\EXTENSIONS\\BIRD.BAK",
    0x31445242u,bird_settings_valid /* BRD1 */
};

static void bird_settings_load(void)
{
    __atomic_store_n(&bird_settings,extension_settings_load(&bird_settings_file),__ATOMIC_RELEASE);
}

static int bird_settings_change(z72_u32 mask,z72_u32 bits)
{
    z72_u32 before=__atomic_load_n(&bird_settings,__ATOMIC_ACQUIRE);
    z72_u32 value=(before&~mask)|bits;
    if (value==before) return 1;
    if (!extension_settings_save(&bird_settings_file,value)) return 0;
    __atomic_store_n(&bird_settings,value,__ATOMIC_RELEASE);
    return 1;
}

static z72_u32 bird_settings_mode(void)
{
    return __atomic_load_n(&bird_settings,__ATOMIC_ACQUIRE)&BIRD_MODE_MASK;
}

static int bird_settings_select(z72_u32 mode)
{
    return bird_settings_change(BIRD_MODE_MASK,mode);
}

static z72_u32 bird_settings_subject(z72_u32 preset,z72_u32 subject)
{
    return __atomic_load_n(&bird_settings,__ATOMIC_ACQUIRE)&(1u<<(BIRD_PRESET_SHIFT+preset)) ?
        Z72_CFG_BIRD_SUBJECT : subject;
}

static int bird_settings_set_subject(z72_u32 preset,z72_u32 subject)
{
    z72_u32 bit=1u<<(BIRD_PRESET_SHIFT+preset);
    return bird_settings_change(bit,subject==Z72_CFG_BIRD_SUBJECT ? bit : 0);
}

static z72_u32 bird_settings_shortcut(z72_u32 button)
{
    z72_u32 target=(__atomic_load_n(&bird_settings,__ATOMIC_ACQUIRE)>>(BIRD_SHORTCUT_SHIFT+2u*button))&3u;
    return target ? Z72_AF_SHORTCUT_TRACKING_TARGET+target : 0;
}

static int bird_settings_set_shortcut(z72_u32 button,z72_u32 target)
{
    z72_u32 shift=BIRD_SHORTCUT_SHIFT+2u*button;
    return bird_settings_change(3u<<shift,(target ? target-Z72_AF_SHORTCUT_TRACKING_TARGET : 0)<<shift);
}

#endif
