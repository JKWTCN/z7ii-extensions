/* SPDX-License-Identifier: MIT */
#ifndef Z72_F2_MENU_H
#define Z72_F2_MENU_H
#include "features.h"
enum { Z72_F2_BUTTONS=5 };
struct z72_f2_action {
    z72_u32 title;
    struct z72_menu_page (*prepare_choice)(void);
    z72_menu_callback open;
    z72_u32 (*target)(z72_u32 button); /* Zero is unassigned. */
    int (*save)(z72_u32 button,z72_u32 target);
    z72_u32 (*icon)(z72_u32 target);
    z72_u32 (*name)(z72_u32 target);
};
void z72_f2_add_right(z72_u32 events[][4],z72_u32 count,z72_u32 callback,z72_u32 destination);
int z72_f2_prepare(struct z72_menu_page *initial);
void z72_f2_install(void);
z72_u32 z72_f2_current_button(void);
z72_u32 z72_f2_native_assignment(z72_u32 button);
int z72_f2_photo_context(void);
int z72_f2_pressed(z72_u32 packet,z72_u32 button);
int z72_f2_held(z72_u32 packet,z72_u32 button);
z72_u32 z72_f2_active_target(const struct z72_f2_action *action,z72_u32 button);
int z72_f2_assign(const struct z72_f2_action *action,z72_u32 button,z72_u32 target,
                  z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d);
#endif
