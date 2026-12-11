/* SPDX-License-Identifier: MIT */
/* The panel of a feature's photo i-menu item (C 1.70). The item's tile is
 * Choose image area's, so OK or a tap opens that panel natively; its page is
 * replaced here with one tile per choice, titled and labelled with the
 * feature's choice texts, and confirm saves the choice through the feature.
 *
 * Choose image area applies every cursor move at once: 1060263a looks the
 * cursor up in its RAM value table and writes setting 0x58c. Native input on
 * the panel therefore runs with that table's keys hidden, so the lookup finds
 * nothing, and a change that still gets through is written back. */
#include "i_menu_item_panel.h"
#include "i_menu_items.h"
#include "photo_af_i.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define HALF(a) (*(volatile unsigned short *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum { MAX_CHOICES=Z72_I_MENU_MAX_CHOICES };
enum {
    SHOOTING_MODE=0xb25519b8u, APP_STATE=0xb1821964u, PANEL_OPEN=1,
    PANEL=0xb1824270u, PANEL_PAGE=0x70,
    /* {u8 function, u8, u16 count, {value, index}[]}, then per-row status pairs. */
    VALUES=0xb20327b4u, VALUE_COUNT=2, STATUS=0x194, STATUS_ROWS=12, SELECTED_STATUS=0x1f8,
    CURSOR=0xb1824564u, ROOT_CURSOR=4, PANEL_CURSOR=0xc, PREVIOUS_CURSOR=0x1c,
    NAV=0xb203250cu,
    GET_SETTING=0x1063c7d5u, SET_SETTING=0x1063c7e1u
};
/* Choose image area: function 3, panel scene 0x32, setting 0x58c. */
enum {
    IMAGE_AREA_FUNCTION=3, IMAGE_AREA_SCENE=0x32, IMAGE_AREA_SETTING=0x58c,
    VALUE_TABLE_LITERAL=0x10602454u, VALUE_TABLE=0xb184e8a0u, VALUE_TABLE_COUNT=5, NO_KEY=0xffffffffu,
    STOCK_HEADER=0x932u, STOCK_SLOTS=16, STOCK_FIRST_TILE=3, STOCK_TILES=5, STOCK_FOOTER=15,
    /* The layout the photo AF picker uses: a title, count tiles, then the footer. */
    LAYOUT=0x1c, TILE_PITCH=120
};
enum { RECORD_WORDS=5, SPEC_WORDS=9, OUTLINE_WORDS=6, RECTS=4, TEXT_KIND=1 };

/* One page per display: the rear screen when it shows the panel first, else the viewfinder. */
static const struct { u32 page,entries; } stock[2]={
    {0xb2bc6bfcu,0x116c7b48u},
    {0xb2bc7214u,0x116c7bc8u}
};
/* {value, index} pairs: FX, DX, 5:4, 1:1, 16:9. */
static const u32 stock_values[VALUE_TABLE_COUNT][2]={{0,0},{1,1},{2,2},{8,3},{4,4}};

struct panel_page {
    u32 header[3],entries[MAX_CHOICES+2][2];
    u32 title[RECORD_WORDS],title_spec[SPEC_WORDS],title_rows[MAX_CHOICES][RECORD_WORDS];
    u32 tiles[MAX_CHOICES][RECORD_WORDS],tile_specs[MAX_CHOICES][SPEC_WORDS];
    u32 labels[MAX_CHOICES][RECORD_WORDS],rects[MAX_CHOICES][RECTS][2];
    u32 outlines[MAX_CHOICES][OUTLINE_WORDS];
};

static struct panel_page pages[2];
static const struct z72_i_menu_item *built[2],*shown;
/* The cursor of the open panel, kept across its redraws. */
static u32 panel_cursor;
static int opening;
static int ready;

static void copy_words(u32 *to,u32 from,u32 count)
{
    for (u32 i=0;i<count;++i) to[i]=WORD(from+i*4);
}

static int stock_matches(void)
{
    if (WORD(VALUE_TABLE_LITERAL)!=VALUE_TABLE) return 0;
    for (u32 i=0;i<VALUE_TABLE_COUNT;++i)
        if (WORD(VALUE_TABLE+i*8)!=stock_values[i][0] || WORD(VALUE_TABLE+i*8+4)!=stock_values[i][1]) return 0;
    for (u32 i=0;i<2;++i) {
        u32 entries=stock[i].entries;
        if (WORD(stock[i].page)!=STOCK_HEADER || WORD(stock[i].page+4)!=entries ||
            WORD(stock[i].page+8)!=STOCK_SLOTS || !WORD(entries) ||
            !WORD(entries+STOCK_FIRST_TILE*8) || !WORD(entries+STOCK_FOOTER*8)) return 0;
    }
    return 1;
}

int z72_i_menu_item_panel_prepare(void)
{
    ready=stock_matches();
    return ready;
}

static void label_choices(u32 (*rows)[RECORD_WORDS],u32 count,u32 first_text)
{
    for (u32 i=0;i<count;++i) {
        rows[i][0]=i;
        rows[i][1]=TEXT_KIND;
        rows[i][2]=first_text+i;
        rows[i][3]=rows[i][4]=0;
    }
}

static void build_title(struct panel_page *out,u32 stock_title,u32 count,u32 first_text)
{
    copy_words(out->title,stock_title,RECORD_WORDS);
    copy_words(out->title_spec,out->title[0],SPEC_WORDS);
    label_choices(out->title_rows,count,first_text);
    out->title[0]=(u32)out->title_spec;
    out->title_spec[1]=(u32)out->title_rows;
    out->title_spec[2]=count;
}

/* Every tile clones the first stock tile, shifted so the row stays centred. */
static void build_tiles(struct panel_page *out,u32 stock_tile,u32 count,u32 first_text)
{
    u32 stock_spec=WORD(stock_tile+4);
    int shift=((int)STOCK_TILES-(int)count)*TILE_PITCH/2;
    label_choices(out->labels,count,first_text);
    for (u32 i=0;i<count;++i) {
        u32 *spec=out->tile_specs[i];
        copy_words(out->tiles[i],stock_tile,RECORD_WORDS);
        copy_words(spec,stock_spec,SPEC_WORDS);
        spec[0]=0; /* Widget id, assigned by the render. */
        copy_words(out->outlines[i],out->tiles[i][4],OUTLINE_WORDS);
        out->tiles[i][1]=(u32)spec;
        out->tiles[i][4]=(u32)out->outlines[i];
        spec[1]=(u32)out->labels;
        spec[2]=count;
        /* Rects are {top<<16|left, bottom<<16|right}. */
        u32 x=(u32)(shift+(int)(i*TILE_PITCH));
        for (u32 rect=0;rect<RECTS;++rect) {
            u32 from=WORD(stock_spec+(3+rect)*4);
            for (u32 corner=0;corner<2;++corner) {
                u32 point=WORD(from+corner*4);
                out->rects[i][rect][corner]=(point&0xffff0000u)|((point+x)&0xffffu);
            }
            spec[3+rect]=(u32)out->rects[i][rect];
        }
        out->entries[i+1][0]=(u32)out->tiles[i];
        out->entries[i+1][1]=1;
    }
}

static void build(struct panel_page *out,u32 stock_entries,const struct z72_i_menu_item *item)
{
    u32 count=item->choice_count;
    out->header[0]=IMAGE_AREA_SCENE|(LAYOUT<<8);
    out->header[1]=(u32)out->entries;
    out->header[2]=count+2;
    build_title(out,WORD(stock_entries),count,z72_i_menu_items_first_choice_text(item));
    out->entries[0][0]=(u32)out->title;
    out->entries[0][1]=WORD(stock_entries+4);
    build_tiles(out,WORD(stock_entries+STOCK_FIRST_TILE*8),count,z72_i_menu_items_first_tile_text(item));
    copy_words(out->entries[count+1],stock_entries+STOCK_FOOTER*8,2);
}

/* The panel's values become the choice indexes, all enabled, with the cursor on the current one. */
static void load_values(u32 count,u32 choice)
{
    for (u32 i=0;i<count;++i) {
        WORD(VALUES+4+i*8)=i;
        WORD(VALUES+8+i*8)=i;
        WORD(VALUES+STATUS+i*8)=0;
        WORD(VALUES+STATUS+4+i*8)=0;
    }
    HALF(VALUES+VALUE_COUNT)=count;
    WORD(CURSOR+PANEL_CURSOR)=choice;
    WORD(CURSOR+PREVIOUS_CURSOR)=choice;
    WORD(VALUES+SELECTED_STATUS)=choice;
    WORD(NAV)=count;
    WORD(NAV+4)=choice;
}

int z72_i_menu_item_panel_draw(u32 scene,u32 lcd,u32 evf,u32 pool,u32 parent,u32 *result)
{
    if (!ready || scene!=IMAGE_AREA_SCENE || !lcd || !evf || !pool || WORD(SHOOTING_MODE) ||
        BYTE(VALUES)!=IMAGE_AREA_FUNCTION) return 0;
    /* The root cursor keeps the tile that opened the panel. */
    const struct z72_i_menu_item *item=z72_i_menu_items_in_tile(WORD(CURSOR+ROOT_CURSOR));
    if (!item) return 0;
    /* A redraw of the open panel (event 2) keeps its cursor. */
    u32 choice=opening || item!=shown ? item->current() : panel_cursor;
    if (choice>=item->choice_count) choice=0;
    opening=0;
    panel_cursor=choice;
    u32 display=z72_photo_i_panel_first_display() ? 0 : 1;
    struct panel_page *page=&pages[display];
    /* Rebuilding under live widgets (event 2 redraws) would move their records. */
    if (built[display]!=item) {
        build(page,stock[display].entries,item);
        built[display]=item;
    }
    load_values(item->choice_count,choice);
    shown=item;
    *result=z72_photo_i_panel_show(scene,(u32)page->header,item->choice_count,lcd,evf,pool,parent);
    return 1;
}

int z72_i_menu_item_panel_open(void)
{
    if (!shown || WORD(SHOOTING_MODE) || BYTE(APP_STATE)!=PANEL_OPEN ||
        HALF(VALUES+VALUE_COUNT)!=shown->choice_count) return 0;
    u32 page=WORD(PANEL+PANEL_PAGE);
    return page==(u32)pages[0].header || page==(u32)pages[1].header;
}

void z72_i_menu_item_panel_opening(void)
{
    opening=1;
}

u32 z72_i_menu_item_panel_count(void)
{
    return shown ? shown->choice_count : 0;
}

void z72_i_menu_item_panel_choose(u32 choice)
{
    if (z72_i_menu_item_panel_open() && choice<shown->choice_count) shown->select(choice);
}

static void set_value_keys(int hidden)
{
    for (u32 i=0;i<VALUE_TABLE_COUNT;++i)
        WORD(VALUE_TABLE+i*8+4)=hidden ? NO_KEY : stock_values[i][1];
}

void z72_i_menu_item_panel_guard_begin(struct z72_i_menu_item_panel_guard *guard,int moves_cursor)
{
    guard->active=ready && !WORD(SHOOTING_MODE);
    guard->hidden=0;
    if (!guard->active) return;
    guard->image_area=CALL(GET_SETTING,u32,u32)(IMAGE_AREA_SETTING);
    /* Only around cursor moves: the root tiles look their values up in the
     * same table whenever the i menu redraws, e.g. when the panel closes. */
    guard->hidden=moves_cursor && z72_i_menu_item_panel_open();
    if (guard->hidden) set_value_keys(1);
}

void z72_i_menu_item_panel_guard_end(const struct z72_i_menu_item_panel_guard *guard)
{
    if (!guard->active) return;
    if (guard->hidden) set_value_keys(0);
    if (!z72_i_menu_item_panel_open()) return;
    panel_cursor=WORD(CURSOR+PANEL_CURSOR);
    /* A move that skipped the table, e.g. a native tap that missed the panel's own tiles. */
    if (CALL(GET_SETTING,u32,u32)(IMAGE_AREA_SETTING)!=guard->image_area)
        CALL(SET_SETTING,u32,u32,u32)(IMAGE_AREA_SETTING,guard->image_area);
}
