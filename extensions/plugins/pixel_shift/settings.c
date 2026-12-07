/* SPDX-License-Identifier: MIT */
#include "pixel_shift.h"
#include "extension_settings.h"

/* Store the requested repeat mode and indices for the five saved options.
 * A single set only changes the active mode until the group ends. */
static const unsigned char shifts[PIXEL_FIELDS]={0,2,4,7,10,13};
static const unsigned char masks[PIXEL_FIELDS]={3,3,7,7,7,7};
static const unsigned char limits[PIXEL_FIELDS]={3,4,6,7,PIXEL_STEP_CHOICES,PIXEL_STEP_CHOICES};
enum { DEFAULT_DELAY_10S_INDEX=5, DEFAULT_SETTINGS=(DEFAULT_DELAY_10S_INDEX<<4)|(3u<<10)|(3u<<13) };

static z72_u32 settings_word=DEFAULT_SETTINGS,active_mode;

static int valid(z72_u32 value)
{
    if (value>=1u<<16 || (value&3u)==PIXEL_ONE) return 0;
    for (z72_u32 field=0;field<PIXEL_FIELDS;++field)
        if (((value>>shifts[field])&masks[field])>=limits[field]) return 0;
    return 1;
}

static struct extension_settings_file settings=Z72_EXTENSION_SETTINGS("PIXELDEV",0x314c5850u,valid);

void pixel_load_settings(void)
{
    int value=extension_settings_select(&settings);
    PIXEL_STORE(settings_word,value<0 ? DEFAULT_SETTINGS : (z72_u32)value);
}

int pixel_repeat_saved(void)
{
    return (PIXEL_LOAD(settings_word)&3u)==PIXEL_REPEAT;
}

void pixel_restore_repeat(void)
{
    PIXEL_STORE(active_mode,PIXEL_REPEAT);
}

z72_u32 pixel_setting(z72_u32 field)
{
    if (field==PIXEL_MODE) return PIXEL_LOAD(active_mode);
    return (PIXEL_LOAD(settings_word)>>shifts[field])&masks[field];
}

int pixel_save_setting(z72_u32 field,z72_u32 value)
{
    if (field>=PIXEL_FIELDS || value>=limits[field]) return 0;
    z72_u32 previous=PIXEL_LOAD(settings_word),shift=shifts[field];
    z72_u32 stored=field==PIXEL_MODE && value==PIXEL_ONE ? PIXEL_OFF : value;
    z72_u32 next=(previous&~((z72_u32)masks[field]<<shift))|(stored<<shift);
    if (next!=previous && !extension_settings_save(&settings,next)) return 0;
    PIXEL_STORE(settings_word,next);
    if (field==PIXEL_MODE) PIXEL_STORE(active_mode,value);
    return 1;
}

void pixel_finish_single(void)
{
    z72_u32 one=PIXEL_ONE;
    __atomic_compare_exchange_n(&active_mode,&one,PIXEL_OFF,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
}
