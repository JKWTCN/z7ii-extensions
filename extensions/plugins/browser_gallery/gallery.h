/* SPDX-License-Identifier: MIT */
#ifndef Z72_BROWSER_GALLERY_H
#define Z72_BROWSER_GALLERY_H

#include "protocol.h"
#include "z72.h"

enum gallery_change { GALLERY_CHANGE_OK, GALLERY_START_FAILED, GALLERY_SAVE_FAILED };
int gallery_service_prepare(void);
void gallery_service_bind(void);
int gallery_start_worker(void);
int gallery_enabled(void);
int gallery_holds_wifi(void);
void gallery_wake_worker(void);
void gallery_publish_enabled(int enabled);
z72_u32 gallery_status(z72_u32 *buffer);

void gallery_load_settings(void);
void gallery_restore_settings(void);
void gallery_change_enabled(int enabled);
enum gallery_change gallery_last_change(void);
void gallery_menu_poll(void);

#endif
