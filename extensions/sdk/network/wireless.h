/* SPDX-License-Identifier: MIT */
#ifndef Z72_WIRELESS_H
#define Z72_WIRELESS_H

#include "z72.h"

struct z72_buffer;
struct z72_task_wake;
int z72_wireless_acquire(struct z72_buffer *buffer,z72_u32 bytes,z72_u32 keep);
int z72_wireless_available(void);
void z72_wireless_set_options(z72_u32 options);
void *z72_wireless_shared(z72_u32 offset);
void z72_wifi_idle_install(void);
void z72_wireless_register_wake(struct z72_task_wake *wake);
void z72_wireless_notify_network(void);
void z72_wireless_mark_pc_init_hooked(void);
int z72_wireless_pc_init_hooked(void);
void z72_wireless_mark_wakeup_armed(void);
int z72_wireless_network_wakeup_armed(void);
z72_u32 z72_wireless_network_hint(void);

#endif
