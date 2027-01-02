/* SPDX-License-Identifier: MIT */
#ifndef Z72_TEST_WIRELESS_AUX_BLOB_H
#define Z72_TEST_WIRELESS_AUX_BLOB_H

#include "z72.h"

#define WIFI_AUX_IMAGE_BYTES 64u
#define WIFI_AUX_BSS_BYTES 128u
#define WIFI_AUX_AP_OFFSET 0u
#define WIFI_AUX_STA_OFFSET 4u
#define WIFI_AUX_INIT_OFFSET 8u
#define WIFI_AUX_RADIO_STOP_OFFSET 12u
#define WIFI_AUX_AP_STOP_OFFSET 16u
#define WIFI_AUX_CONTROL_OFFSET 64u
#define WIFI_AUX_ENABLE_OFFSET 68u
#define WIFI_AUX_RELOCATION_COUNT 1u
#define Z72_AUX_CLIENT_MASK 7u

static const unsigned char wifi_aux_blob[WIFI_AUX_IMAGE_BYTES] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01,
    0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
    0x10, 0x00, 0x00, 0x00
};
static const z72_u32 wifi_aux_relocations[WIFI_AUX_RELOCATION_COUNT] = { 24u };

#endif
