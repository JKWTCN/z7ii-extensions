/* SPDX-License-Identifier: MIT */
#include "grid.h"
#include "menu_font.h"

typedef z72_u32 u32;
typedef u32 (*action)(u32,u32,u32,u32);
enum { ROWS=5, EVENTS=17, FIRST_ID=0x2ff8u, LAYOUT=0x1187c540u };
static volatile u32 *const header=(volatile u32 *)0xb18509fcu;
static volatile u32 *const page=(volatile u32 *)0xb2bbb56cu;
static const u32 (*const stock_rows)[7]=(const u32 (*)[7])0x116e16f4u;
static const u32 *const stock_maps=(const u32 *)0x1171e804u;
static const u32 *const stock_callbacks=(const u32 *)0x10968d64u;
static const enum grid_style styles[ROWS]={GRID_OFF,GRID_TWO,GRID_THIRDS,GRID_FOUR,GRID_GOLDEN};
static struct {
    u32 rows[ROWS][7],maps[ROWS],events[ROWS][EVENTS][4],callbacks[5];
} menu;
static u32 first_text;

static u32 pick(enum grid_style style,u32 a,u32 b,u32 c,u32 d)
{
    if (!grid_save(style)) return 1;
    action notify=(action)(style==GRID_OFF ? 0x106c7c69u : 0x106c7c5fu);
    return notify(a,b,c,d);
}

#define PICK(name,style) static u32 name(u32 a,u32 b,u32 c,u32 d) { return pick(style,a,b,c,d); }
PICK(off,GRID_OFF)
PICK(two,GRID_TWO)
PICK(thirds,GRID_THIRDS)
PICK(four,GRID_FOUR)
PICK(golden,GRID_GOLDEN)
#undef PICK

static u32 init(u32 current,u32 b,u32 c,u32 d)
{
    (void)b; (void)c; (void)d;
    u32 row=0,style=grid_style();
    while (row<ROWS && styles[row]!=style) ++row;
    const u32 id=FIRST_ID+(row<ROWS ? row : 0);
    if (((u32 (*)(void))0x1063bf77u)()!=1)
        ((void (*)(u32,u32))0x10638983u)(current,id);
    return ((u32 (*)(u32,u32,u32))0x1063ac0du)(current,id,1);
}

int grid_menu_prepare(void)
{
    if (page[0]!=0x01880002u || page[4]!=(u32)stock_callbacks || page[10]!=(u32)header ||
        header[1]!=0x1187c500u || header[3]!=(u32)stock_rows || header[4]!=(u32)stock_maps ||
        header[5]!=0x20002u || *(const u32 *)LAYOUT!=ROWS || stock_callbacks[0]!=0x106c17a9u) return 0;
    for (u32 r=0;r<2;++r)
        if (((const u32 *)stock_maps[r])[(EVENTS-1)*4]!=0x31au) return 0;
    static const action actions[ROWS]={off,two,thirds,four,golden};
    for (u32 r=0;r<ROWS;++r) {
        const u32 stock=r==0 ? 1u : 0u;
        const u32 *events=(const u32 *)stock_maps[stock];
        for (u32 k=0;k<7;++k) menu.rows[r][k]=stock_rows[stock][k];
        /* Off keeps its stock localized resource. The other four labels
         * use permanent text IDs allocated by the shared menu service. */
        if (r) menu.rows[r][0]=first_text+r-1;
        menu.rows[r][6]=FIRST_ID+r;
        for (u32 n=0;n<EVENTS;++n) {
            u32 *event=menu.events[r][n];
            for (u32 k=0;k<4;++k) event[k]=events[n*4+k];
            if (event[0]==0x257 || event[0]==0x27d) event[1]=(u32)actions[r];
        }
        menu.maps[r]=(u32)menu.events[r];
    }
    for (u32 k=0;k<5;++k) menu.callbacks[k]=stock_callbacks[k];
    menu.callbacks[0]=(u32)init;
    return 1;
}

void grid_menu_publish(void)
{
    page[4]=(u32)menu.callbacks;
    header[1]=LAYOUT;
    header[3]=(u32)menu.rows;
    header[4]=(u32)menu.maps;
    __asm__ volatile("dmb sy" ::: "memory");
    header[5]=(ROWS<<16)|ROWS;
}

static void bind(u32 text,u32 icon) { (void)icon; first_text=text; }
static const unsigned short *label(u32 language,u32 offset)
{
    static const unsigned short *const sizes[]={u"2x2",u"3x3",u"4x4"};
    static const unsigned short *const golden_ratio[]={u"Golden ratio",u"黄金分割",u"黃金分割"};
    return offset<3 ? sizes[offset] : golden_ratio[language];
}

/* Outlines borrowed from the C 1.70 faces, including 割 in the Japanese face. */
static const struct z72_menu_glyph glyphs[]={
    {0,207,0x109f3a34u},
    {0x5206,252,0x109e2fe2u+0x1ee35u}, {0x5272,277,0x10b664adu+0x188d2u},
    {0x91d1,303,0x10972c2cu+0x26691u}, {0x9ec3,349,0x10972c2cu+0x3ef35u},
    {0x9ec4,312,0x109e2fe2u+0x2444au}
};
static const unsigned short font_labels[]={3};
static const struct z72_menu_font font={glyphs,sizeof(glyphs)/sizeof(*glyphs),font_labels,1};
const struct z72_menu_resources grid_resources={.labels=4,.label=label,.bind=bind,.menu_font=&font};
