/* SPDX-License-Identifier: MIT */
#ifndef Z72_SHUTTER_SOUND_H
#define Z72_SHUTTER_SOUND_H
#include "features.h"

enum { SOUND_CLIP_COUNT=5, SOUND_VOLUME_MAX=5 };
enum { SOUND_BURST_FIRST, SOUND_BURST_EVERY, SOUND_BURST_RESTART, SOUND_BURST_MODE_COUNT };
enum sound_setting { SOUND_FILE, SOUND_BURST, SOUND_VOLUME };
struct sound_preload_timing {
    z72_u32 attempts,read_ms;
};
void sound_load_settings(void);
z72_u32 sound_setting(enum sound_setting field);
int sound_save(enum sound_setting field,z72_u32 value);
int sound_load_clip(char drive,z72_u32 clip,struct sound_preload_timing *timing);
int sound_available(z72_u32 clip);
int sound_unavailable(z72_u32 clip);
void sound_preview(void);
extern const struct z72_feature_setup sound_menu;
extern const struct z72_diagnostics_source sound_diagnostics;
#endif
