/* SPDX-License-Identifier: MIT */
#ifndef Z72_CROP_MASK_H
#define Z72_CROP_MASK_H
#include "features.h"
#include "i_menu_items.h"

/* Index 0 is Off. Add a ratio here and its menu row follows; native choice
 * pages have 2 to 6 rows. The index is the saved setting. */
enum { CROP_OFF, CROP_1_1, CROP_4_3, CROP_16_9, CROP_2_1, CROP_65_24, CROP_RATIO_COUNT };

struct crop_ratio {
    unsigned short width,height; /* Zero for Off. */
    const char *status; /* Setup menu right column. */
    const unsigned short *label; /* Choice row; Off is localized by the menu. */
};

extern __attribute__((visibility("hidden"))) const struct crop_ratio crop_ratios[CROP_RATIO_COUNT];
extern __attribute__((visibility("hidden"))) const struct z72_feature_setup crop_mask_menu;
extern __attribute__((visibility("hidden"))) struct z72_i_menu_item crop_mask_i_menu_item;
extern __attribute__((visibility("hidden"))) const struct z72_menu_resources crop_mask_resources;

z72_u32 crop_mask_ratio(void);
int crop_mask_save(z72_u32 ratio);
#endif
