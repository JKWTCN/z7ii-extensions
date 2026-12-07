/* SPDX-License-Identifier: MIT */
#ifndef Z72_WIRELESS_AUX_H
#define Z72_WIRELESS_AUX_H

typedef unsigned int u32;
struct z72_aux_network_client {
    void (*changed)(u32 previous,u32 mode,int start);
};

__attribute__((visibility("hidden"))) u32 z72_wifi_aux_ap(u32,volatile u32 *);
__attribute__((visibility("hidden"))) u32 z72_wifi_aux_sta(u32,volatile u32 *);
u32 z72_aux_network_mode(void);
extern __attribute__((visibility("hidden"))) const struct z72_aux_network_client *const z72_aux_clients[];

#endif
