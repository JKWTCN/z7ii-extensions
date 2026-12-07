/* SPDX-License-Identifier: MIT */
#ifndef Z72_INVERTED_H
#define Z72_INVERTED_H
#include "playback.h"

extern const struct z72_playback_client photo_play_client;
z72_u32 photo_play_enabled(void);
void photo_play_set_enabled(z72_u32 enabled);
int photo_prefill_prepare(void);
void photo_prefill_install(void);
int photo_draw_prepare(void);
z72_u32 photo_draw_playback(volatile z72_u32 *message);
#endif
