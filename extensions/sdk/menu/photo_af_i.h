/* SPDX-License-Identifier: MIT */
#ifndef Z72_PHOTO_AF_I_H
#define Z72_PHOTO_AF_I_H
#include "i_menu.h"
int z72_photo_af_i_prepare(void);
/* For the other setting panels drawn through the same private copy. */
z72_u32 z72_photo_i_panel_first_display(void);
z72_u32 z72_photo_i_panel_show(z72_u32 scene,z72_u32 page,z72_u32 count,z72_u32 lcd,z72_u32 evf,
    z72_u32 pool,z72_u32 parent);
extern __attribute__((visibility("hidden"))) const struct z72_i_menu_client z72_photo_af_i;
#endif
