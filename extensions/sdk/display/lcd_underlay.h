/* SPDX-License-Identifier: MIT */
#ifndef Z72_LCD_UNDERLAY_H
#define Z72_LCD_UNDERLAY_H
#include "lcd_orientation.h"

/* Feature content seeded into the rear-screen OSD of photo live view each
 * time the native GUI clears it. It sits above the image and below the stock
 * shooting information. Layers paint in feature registry order. */
struct z72_lcd_texture {
    const void *rgba; /* Cache-clean straight RGBA, rows of stride pixels. */
    /* The stride is a multiple of 16 pixels and the height a multiple of 8. */
    z72_u32 width,height,stride;
};

/* Reserved: marks content lost while live view was replaced. */
#define Z72_LCD_UNDERLAY_STALE 0xffffffffu

struct z72_lcd_underlay {
    /* Zero while hidden, otherwise a token for the content, never
     * Z72_LCD_UNDERLAY_STALE. A changed token repaints the whole screen.
     * Read by the GUI and graphics tasks. */
    z72_u32 (*content)(void);
    /* Graphics task: paint the content with z72_lcd_underlay_texture.
     * Return zero when it was unavailable; a later clear retries. */
    int (*paint)(z72_u32 content);
    /* Optional, graphics task: nonzero when the stock GUI erased the painted
     * content outside the clear queue. Pixels are 32-bit with alpha in the
     * top byte. */
    int (*erased)(z72_u32 content,const volatile z72_u32 *canvas);
};

/* Stretch a texture over area in top-left screen coordinates, or over the
 * whole screen if area is null, limited to the region being cleared. */
void z72_lcd_underlay_texture(const struct z72_lcd_texture *texture,const struct z72_lcd_box *area);

/* The rear-screen OSD is allocated at full size, with no display work queued. */
int z72_lcd_underlay_ready(void);
int z72_lcd_underlay_painted(const struct z72_lcd_underlay *layer);

z72_u32 z72_lcd_underlay_prepare(void); /* Returns the number of layers. */
z72_u32 z72_lcd_underlay_draw(volatile z72_u32 *message); /* Graphics task. */
void z72_lcd_underlay_update(void);  /* GUI task, after the features' update_live. */
void z72_lcd_underlay_present(void); /* GUI task, after the features' after_live. */
#endif
