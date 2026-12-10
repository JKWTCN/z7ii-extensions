/* SPDX-License-Identifier: MIT */
#include "reference.h"
#include "card_read.h"
#include "display_state.h"
#include "lcd_underlay.h"
#include "reference_files.h"

#define WORD Z72_DISPLAY_WORD
enum { LCD_W=Z72_LCD_WIDTH };
enum asset_action { RELOAD, SELECT_IMAGE, SELECT_OPACITY };

/* The native menu and startup use staging. The graphics task reads only
 * the displayed copy, while holding the same asset lock as its publisher. */
static _Alignas(64) struct composition_file staging,composition_asset;
static u32 composition_image_ready,composition_requested,composition_asset_busy,composition_revision;
static u32 composition_boot_pending;
static u32 composition_anchors[3][3];
static const struct z72_lcd_texture composition_texture={
    composition_asset.rgba,REFERENCE_W,REFERENCE_H,REFERENCE_STRIDE
};
static const struct z72_lcd_underlay composition_layer;
static const unsigned char composition_alpha[REFERENCE_OPACITIES]={
    26,64,128,191,255,51,77,102,153,179,204,230
};

static void composition_select_anchors(void)
{
    for (u32 row=0;row<3;++row) {
        for (u32 col=0;col<3;++col) {
            u32 x=(2+3*col)*REFERENCE_W/10, y=(2+3*row)*REFERENCE_H/10;
            u32 alpha=composition_asset.rgba[4*(y*REFERENCE_STRIDE+x)+3];
            if (!alpha) {
                /* Include sparse PNGs whose visible pixels miss the grid centers. */
                for (u32 sy=row*REFERENCE_H/3;sy<(row+1)*REFERENCE_H/3;++sy) {
                    for (u32 sx=col*REFERENCE_W/3;sx<(col+1)*REFERENCE_W/3;++sx) {
                        u32 candidate=composition_asset.rgba[4*(sy*REFERENCE_STRIDE+sx)+3];
                        if (candidate>alpha) { x=sx; y=sy; alpha=candidate; }
                    }
                }
            }
            composition_anchors[row][col]=alpha ? 2*y*LCD_W+2*x+1 : 0;
        }
    }
}

const struct composition_file *composition_read(u32 slot)
{
    u32 file[10];
    if (!z72_reference_open(file,slot)) return 0;
    int ready=file[6]==REFERENCE_BYTES && !file[7] &&
        card_read(file,&staging,sizeof(staging),REFERENCE_BYTES,1);
    return card_close(file) && ready && reference_header_valid(staging.header) ? &staging : 0;
}

static int load_asset(u32 options,enum asset_action action)
{
    if (__atomic_exchange_n(&composition_asset_busy,1,__ATOMIC_ACQUIRE)) return 0;
    u32 slot=composition_slot(options),revision=z72_reference_revision(slot);
    const struct composition_file *loaded=composition_read(slot);
    if ((action==SELECT_IMAGE && !loaded) || (action!=RELOAD && !composition_save(options))) {
        __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
        return 0;
    }
    __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
    if (loaded) {
        u32 alpha=composition_alpha[composition_opacity(options)];
        for (u32 i=0;i<sizeof(composition_asset.rgba);i+=4) {
            for (u32 c=0;c<3;++c) composition_asset.rgba[i+c]=loaded->rgba[i+c];
            composition_asset.rgba[i+3]=(unsigned char)((loaded->rgba[i+3]*alpha+127u)/255u);
        }
        composition_select_anchors();
        publish(composition_asset.rgba,sizeof(composition_asset.rgba));
    }
    __atomic_store_n(&composition_revision,revision,__ATOMIC_RELEASE);
    __atomic_store_n(&composition_image_ready,loaded!=0,__ATOMIC_RELEASE);
    __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
    return 1;
}

int composition_select_image(u32 slot)
{
    if (slot>=Z72_REFERENCE_SLOTS) return 0;
    return load_asset((composition_options()&~(u32)REFERENCE_SLOT_MASK)|(slot<<REFERENCE_SLOT_SHIFT),
                      SELECT_IMAGE);
}

int composition_select_opacity(u32 opacity)
{
    if (opacity>=REFERENCE_OPACITIES) return 0;
    return load_asset((composition_options()&~(u32)REFERENCE_OPACITY_MASK)|(opacity<<REFERENCE_OPACITY_SHIFT),
                      SELECT_OPACITY);
}

int composition_available(void)
{
    return __atomic_load_n(&composition_image_ready,__ATOMIC_ACQUIRE);
}

void composition_load_selected(void)
{
    if (!composition_available()) load_asset(composition_options(),RELOAD);
}

void composition_set_boot(int enabled)
{
    if (enabled) composition_load_selected();
    __atomic_store_n(&composition_boot_pending,enabled,__ATOMIC_RELEASE);
}

static int composition_live(void)
{
    return (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)==Z72_LCD_OUTPUT && z72_f2_photo_context();
}

static void composition_input(u32 packet)
{
    if (!composition_live()) {
        __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
        return;
    }
    u32 options=composition_options(),button=composition_button(options);
    if (!packet || !button || !composition_available()) return;
    --button;
    u32 pressed=z72_f2_pressed(packet,button);
    if (!pressed && (!(options&REFERENCE_HOLD) || z72_f2_held(packet,button))) return;
    u32 target=pressed ? z72_f2_active_target(&composition_action,button) : 0;
    if (!target) __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
    else if (target==2) __atomic_store_n(&composition_requested,1,__ATOMIC_RELEASE);
    else __atomic_fetch_xor(&composition_requested,1,__ATOMIC_ACQ_REL);
}

static u32 composition_content(void)
{
    return __atomic_load_n(&composition_requested,__ATOMIC_ACQUIRE) && composition_available();
}

static int composition_paint(u32 content)
{
    (void)content;
    if (__atomic_exchange_n(&composition_asset_busy,1,__ATOMIC_ACQUIRE)) return 0;
    int ready=composition_available();
    if (ready) z72_lcd_underlay_texture(&composition_texture,0);
    __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
    return ready;
}

static int composition_anchors_erased(const volatile u32 *pixels)
{
    u32 checked=0;
    for (u32 row=0;row<3;++row) {
        for (u32 col=0;col<3;++col) {
            u32 anchor=composition_anchors[row][col];
            if (!anchor) continue;
            if (pixels[anchor-1]>>24) return 0;
            checked=1;
        }
    }
    return checked;
}

/* load_asset rewrites the anchors under the asset lock. */
static int composition_erased(u32 content,const volatile u32 *pixels)
{
    (void)content;
    if (__atomic_exchange_n(&composition_asset_busy,1,__ATOMIC_ACQUIRE)) return 0;
    int erased=composition_anchors_erased(pixels);
    __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
    return erased;
}

static void composition_update(void)
{
    if (!composition_live()) {
        __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
        return;
    }
    u32 requested=__atomic_load_n(&composition_requested,__ATOMIC_ACQUIRE);
    u32 options=composition_options();
    if (!requested && !z72_lcd_underlay_painted(&composition_layer) &&
        (options&(REFERENCE_BUTTON_MASK|REFERENCE_BOOT)) &&
        z72_reference_revision(composition_slot(options))!=
            __atomic_load_n(&composition_revision,__ATOMIC_ACQUIRE) && z72_lcd_underlay_ready())
        load_asset(options,RELOAD);
    /* Consume startup once, after native display initialization. */
    if (__atomic_load_n(&composition_boot_pending,__ATOMIC_ACQUIRE) && z72_lcd_underlay_ready() &&
        __atomic_exchange_n(&composition_boot_pending,0,__ATOMIC_ACQ_REL) && composition_available())
        __atomic_store_n(&composition_requested,1,__ATOMIC_RELEASE);
}

static const struct z72_lcd_underlay composition_layer={
    .content=composition_content,.paint=composition_paint,.erased=composition_erased
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_composition_reference={
    .setup=&composition_menu,.resources=&composition_resources,.f2=&composition_action,
    .load_settings=composition_load_settings,.observe_input=composition_input,
    .update_live=composition_update,.lcd_underlay=&composition_layer
};
