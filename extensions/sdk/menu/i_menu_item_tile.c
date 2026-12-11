/* SPDX-License-Identifier: MIT */
/* The root tile of a feature's photo i-menu item (C 1.70). The tile is Choose
 * image area's, whose content is one icon widget showing the value. That
 * widget's painter is swapped for one that draws the item's value text in the
 * same pass and focus colours, as Flexible Color does for its Picture Control
 * tile, plus the item's corner icon. The swap is
 * undone whenever the tile stops showing the item. While the tile has the
 * cursor, the root's name bar shows the item's name instead of Choose image area's. */
#include "i_menu_item_tile.h"
#include "i_menu_items.h"
#include "info_i_menu.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum {
    SHOOTING_MODE=0xb25519b8u, ACTIVE_APP=0xb1821b18u, APP_SLOTS=0xb202f728u, I_MENU_APP=0xb1821a08u,
    I_MENU_STATE=0xb1821964u, ROOT_VARIANT=0x31,
    /* Tile records, 200 bytes per tile: +0 tile widget, +8 value icon widget. */
    RECORDS=0xb20970b0u, SECOND_PLANE_RECORDS=0xb2097a10u, RECORD_BYTES=200, SECOND_PLANE_ROOT=0xb18242ecu,
    SLOTS=12, PLANES=2, ITEMS=Z72_I_MENU_MAX_ITEMS, NO_CHOICE=0xffffffffu,
    /* One dynamic text slot per item, 281-284, which no feature or the photo i menu uses. */
    FIRST_TEXT_SLOT=281u, TEXT_STYLE=4u, TEXT_KIND=2u, ICON_KIND=0u,
    CORNER_WIDTH=18u, CORNER_HEIGHT=12u
};
/* The root's name bar, page entry 0: a text widget the native code fills on
 * every redraw from a RAM list of {tile kind, 1, text id, 0, 0}, keyed by the
 * focused tile's kind. Items borrow Choose image area's kind 0, so its entry
 * carries the item's name while an item's tile has the cursor. */
enum {
    NAME_WIDGET=0x8000u, CONTENT=8, CONTENT_KIND=0xc, TEXT_ID_KIND=1u,
    NAME_LIST=0xb1828d78u, IMAGE_AREA_KIND=0u, IMAGE_AREA_NAME=0x380u
};
/* Widget fields. */
enum { PARENT=0x48, PAINTER=0x4c, DIRTY=0x44, VISIBLE=0x28, STYLE=0x34, STYLE_BYTES=16, LEFT=0x10, RIGHT=0x14,
       TEXT_LEFT=0x98, TEXT_RIGHT=0x9c, WIDGET_BYTES=0x120 };

static struct item_tile {
    u32 icon,painter,choice;
    int corner_shown;
    u32 text[WIDGET_BYTES/4],corner[WIDGET_BYTES/4];
} tiles[PLANES][ITEMS];

static u32 draw(u32 widget,u32 predicate);

static int ram(u32 address)
{
    return !(address&3u) && address>=0xb0000000u && address<0xc0000000u-0x100u;
}

static int reset(struct item_tile *tile)
{
    u32 icon=tile->icon;
    if (!icon) return 0;
    if (WORD(icon+PAINTER)==(u32)draw) {
        WORD(icon+PAINTER)=tile->painter;
        WORD(icon+DIRTY)=1;
    }
    CALL(0x1063636du,void,u32 *)(tile->text);
    if (tile->corner_shown) CALL(0x1063636du,void,u32 *)(tile->corner);
    tile->corner_shown=0;
    tile->icon=0;
    tile->choice=NO_CHOICE;
    return 1;
}

static u32 paint(u32 *own,u32 widget,u32 predicate)
{
    for (u32 i=0;i<STYLE_BYTES/4;++i) own[STYLE/4+i]=WORD(widget+STYLE+i*4);
    own[DIRTY/4]=1;
    return CALL(0x10650bd1u,u32,u32 *,u32)(own,predicate);
}

/* Draws in the native icon's pass, with its current focus palette. */
static u32 draw(u32 widget,u32 predicate)
{
    for (u32 plane=0;plane<PLANES;++plane)
        for (u32 item=0;item<ITEMS;++item) {
            struct item_tile *tile=&tiles[plane][item];
            if (tile->icon!=widget) continue;
            if (!WORD(widget+VISIBLE)) return CALL(tile->painter,u32,u32,u32)(widget,predicate);
            u32 drawn=paint(tile->text,widget,predicate);
            if (tile->corner_shown) paint(tile->corner,widget,predicate);
            return drawn;
        }
    return 0;
}

static int attached(u32 parent,u32 child)
{
    return CALL(0x1034fc39u,u32,u32,u32,u32)(parent+0xec,child,0)!=0;
}

static void build(u32 *own,u32 content,u32 kind,u32 left,u32 right,u32 parent)
{
    CALL(0x10361035u,void,void *,u32)(own,WIDGET_BYTES);
    own[2]=content;
    own[3]=kind;
    own[LEFT/4]=left;
    own[RIGHT/4]=right;
    own[VISIBLE/4]=own[0x2c/4]=1;
    own[PARENT/4]=parent;
    CALL(0x10636369u,void,u32 *)(own);
    CALL(0x1065109bu,u32,u32 *,u32)(own,1);
}

static int apply(u32 root,struct item_tile *tile,u32 record,const struct z72_i_menu_item *item)
{
    u32 parent=WORD(record),icon=WORD(record+8);
    if (!ram(parent) || !ram(icon) || WORD(parent+PARENT)!=root || WORD(icon+PARENT)!=parent ||
        CALL(0x10635cefu,u32,u32,u32)(WORD(parent),root)!=parent || !attached(parent,icon))
        return reset(tile);
    u32 choice=item->current(),left=WORD(icon+LEFT),right=WORD(icon+RIGHT);
    if (icon==tile->icon && WORD(icon+PAINTER)==(u32)draw && choice==tile->choice &&
        left==tile->text[TEXT_LEFT/4] && right==tile->text[TEXT_RIGHT/4])
        return 0;
    reset(tile);
    u32 painter=WORD(icon+PAINTER);
    if (!painter || painter==(u32)draw) return 0;
    u32 text_slot=FIRST_TEXT_SLOT+z72_i_menu_items_index(item);
    CALL(0x10636a07u,void,const char *,u32,u32)(item->value_text(choice),text_slot,TEXT_STYLE);
    build(tile->text,text_slot,TEXT_KIND,left,right,parent);
    tile->text[TEXT_LEFT/4]=left;
    tile->text[TEXT_RIGHT/4]=right;
    if (item->tile_icon) {
        /* Rects pack (y<<16)|x; the corner is the value widget's top right. */
        u32 corner_right=right&0xffffu,top=left&0xffff0000u;
        build(tile->corner,item->tile_icon,ICON_KIND,top|(corner_right-CORNER_WIDTH),
            (top+(CORNER_HEIGHT<<16))|corner_right,parent);
        tile->corner_shown=1;
    }
    tile->icon=icon;
    tile->painter=painter;
    tile->choice=choice;
    WORD(icon+PAINTER)=(u32)draw;
    WORD(icon+DIRTY)=WORD(parent+DIRTY)=1;
    return 1;
}

static u32 listed_name;

/* 0 restores Choose image area's name. */
static void list_name(u32 text)
{
    volatile u32 *entry=(volatile u32 *)NAME_LIST;
    if (entry[0]!=IMAGE_AREA_KIND || entry[1]!=TEXT_ID_KIND) return;
    if (entry[2]!=IMAGE_AREA_NAME && entry[2]!=listed_name) return;
    entry[2]=text ? text : IMAGE_AREA_NAME;
    listed_name=text;
}

/* Runs after every input and update, so it follows the cursor onto the item's
 * tile. The list keeps the name for the native redraws; the widget is set now
 * because the bar was already drawn for the new cursor. A text widget lays its
 * text out when the content is set, so a plain store of the text id doesn't
 * change what it draws: set it as the native list refresh (1060fe32) does. */
static int show_focused_name(u32 root)
{
    const struct z72_i_menu_item *item=z72_i_menu_items_focused();
    u32 text=item ? z72_i_menu_items_name(item) : 0;
    list_name(text);
    if (!item) return 0;
    u32 name=CALL(0x10635cefu,u32,u32,u32)(NAME_WIDGET,root);
    if (!ram(name) || WORD(name+PARENT)!=root || WORD(name+CONTENT_KIND)!=TEXT_ID_KIND ||
        !text || WORD(name+CONTENT)==text) return 0;
    CALL(0x106361c9u,void,u32,u32,u32)(name,text,TEXT_ID_KIND);
    CALL(0x1063618bu,void,u32,u32)(name,1);
    return 1;
}

/* The information display's i menu shares the tile records and plane 0. */
static int root_shown(void)
{
    if (z72_info_i_root_shown()) return 1;
    u32 app=BYTE(ACTIVE_APP),variant=BYTE(I_MENU_STATE+1);
    return !WORD(SHOOTING_MODE) && (app==3 || app==4) && WORD(APP_SLOTS+app*4)==I_MENU_APP &&
        !BYTE(I_MENU_STATE) && (variant==0 || variant==ROOT_VARIANT);
}

void z72_i_menu_item_tiles_refresh(void)
{
    if (!z72_i_menu_items_registered()) return;
    if (!root_shown()) return;
    u32 root=CALL(0x1060d027u,u32,void)();
    if (!root) return;
    u32 plane=root==WORD(SECOND_PLANE_ROOT);
    int changed=0,found[ITEMS]={0};
    for (u32 i=0;i<SLOTS;++i) {
        const struct z72_i_menu_item *item=z72_i_menu_items_in_tile(i);
        if (!item) continue;
        /* An item shows its own look in its first slot only. */
        u32 index=z72_i_menu_items_index(item);
        if (found[index]) continue;
        found[index]=1;
        changed|=apply(root,&tiles[plane][index],(plane ? SECOND_PLANE_RECORDS : RECORDS)+RECORD_BYTES*i,item);
    }
    for (u32 index=0;index<ITEMS;++index)
        if (!found[index]) changed|=reset(&tiles[plane][index]);
    changed|=show_focused_name(root);
    if (changed) CALL(0x10635cf7u,void,u32,u32)(root,0x106355dbu);
}

/* The tiles' widgets go with the i menu. */
void z72_i_menu_item_tiles_release(void)
{
    list_name(0);
    for (u32 plane=0;plane<PLANES;++plane)
        for (u32 index=0;index<ITEMS;++index) reset(&tiles[plane][index]);
}
