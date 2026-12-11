/* SPDX-License-Identifier: MIT */
#include "crop_mask.h"
#include "extension_settings.h"
#include "lcd_underlay.h"

typedef z72_u32 u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum {
    LCD_W=Z72_LCD_WIDTH, LCD_H=Z72_LCD_HEIGHT,
    MASK_SIZE=16, /* A uniform texture; the native stride is a multiple of 16 pixels. */
    MASK_ALPHA=192 /* 75% black keeps the scene outside the frame visible. */
};

const struct crop_ratio crop_ratios[CROP_RATIO_COUNT]={
    [CROP_OFF]={0,0,"OFF",0},
    [CROP_1_1]={1,1,"1:1",u"1:1"},
    [CROP_4_3]={4,3,"4:3",u"4:3"},
    [CROP_16_9]={16,9,"16:9",u"16:9"},
    [CROP_2_1]={2,1,"2:1",u"2:1"},
    [CROP_65_24]={65,24,"XPan",u"XPan"},
};

static u32 selected_ratio;
static _Alignas(64) unsigned char mask_rgba[MASK_SIZE*MASK_SIZE*4];
static const struct z72_lcd_texture mask_texture={mask_rgba,MASK_SIZE,MASK_SIZE,MASK_SIZE};

static int valid(u32 ratio) { return ratio<CROP_RATIO_COUNT; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("CROPDEV",0x31505243u,valid);

u32 crop_mask_ratio(void) { return __atomic_load_n(&selected_ratio,__ATOMIC_ACQUIRE); }

int crop_mask_save(u32 ratio)
{
    if (!valid(ratio) || !extension_settings_save(&config,ratio)) return 0;
    __atomic_store_n(&selected_ratio,ratio,__ATOMIC_RELEASE);
    return 1;
}

static void restore(void)
{
    int saved=extension_settings_select(&config);
    __atomic_store_n(&selected_ratio,saved>CROP_OFF ? (u32)saved : CROP_OFF,__ATOMIC_RELEASE);
}

static int prepare(void)
{
    for (u32 i=0;i<sizeof(mask_rgba);i+=4) mask_rgba[i+3]=MASK_ALPHA;
    /* The OSD engine reads the texture from memory. */
    CALL(0x1034f9edu,void,const void *,u32)(mask_rgba,sizeof(mask_rgba));
    return 1;
}

/* Photo live view fills the 3:2 rear screen, so the frame is centered on the
 * whole OSD in panel coordinates, whatever the UI orientation. Wider ratios
 * get bars above and below, narrower ones at the sides. Bars are rounded to
 * even pixels, like the framing grid. Returns the number of bars. */
__attribute__((target("hwdiv")))
static u32 mask_bars(const struct crop_ratio *ratio,struct z72_lcd_box bars[2])
{
    const int width=ratio->width,height=ratio->height;
    if (!width || !height) return 0;
    if (LCD_H*width>LCD_W*height) {
        int bar=(LCD_H*width-LCD_W*height+2*width)/(4*width)*2;
        bars[0]=(struct z72_lcd_box){0,0,LCD_W,bar};
        bars[1]=(struct z72_lcd_box){0,LCD_H-bar,LCD_W,bar};
        return bar ? 2u : 0u;
    }
    int bar=(LCD_W*height-LCD_H*width+2*height)/(4*height)*2;
    bars[0]=(struct z72_lcd_box){0,0,bar,LCD_H};
    bars[1]=(struct z72_lcd_box){LCD_W-bar,0,bar,LCD_H};
    return bar ? 2u : 0u;
}

static u32 mask_content(void)
{
    return crop_mask_ratio();
}

static int mask_paint(u32 content)
{
    struct z72_lcd_box bars[2];
    if (content>=CROP_RATIO_COUNT) return 0;
    u32 count=mask_bars(&crop_ratios[content],bars);
    for (u32 i=0;i<count;++i) z72_lcd_underlay_texture(&mask_texture,&bars[i]);
    return 1;
}

/* Stock readouts draw over the bars, so only report an erase when every probe
 * is transparent. The bars are symmetric about the center, so the probes stay
 * inside them whichever way the canvas rows run. */
static int mask_erased(u32 content,const volatile u32 *canvas)
{
    struct z72_lcd_box bars[2];
    if (content>=CROP_RATIO_COUNT) return 0;
    u32 count=mask_bars(&crop_ratios[content],bars);
    for (u32 i=0;i<count;++i) {
        const struct z72_lcd_box *bar=&bars[i];
        for (u32 quarter=1;quarter<=3;++quarter) {
            u32 x=(u32)bar->x+(bar->w>bar->h ? (u32)bar->w*quarter/4 : (u32)bar->w/2);
            u32 y=(u32)bar->y+(bar->w>bar->h ? (u32)bar->h/2 : (u32)bar->h*quarter/4);
            if (canvas[y*LCD_W+x]>>24) return 0;
        }
    }
    return count!=0;
}

static const struct z72_lcd_underlay mask_layer={
    .content=mask_content,.paint=mask_paint,.erased=mask_erased
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_crop_mask={
    .setup=&crop_mask_menu,.resources=&crop_mask_resources,.prepare_hooks=prepare,.load_settings=restore,.lcd_underlay=&mask_layer,
    .i_menu_item=&crop_mask_i_menu_item
};
