/* SPDX-License-Identifier: MIT */
/* Feature items in the photo i menu (C 1.70). The tables involved are
 * read-only firmware data, except the f1 list page record, so the module
 * keeps extended copies and points the firmware at them:
 * - the f1 Customize i menu list page (a RAM record) gets one row per item,
 *   whose handler writes the item number into the slot being edited;
 * - the f1 item table {item, name, icon, list row} draws the slot overview
 *   and places the list cursor; it is reached through one literal-pool word,
 *   and its lookup's entry count is patched in the code;
 * - the photo item list {item, tile kind, function} turns slots into live
 *   i-menu tiles; its per-mode descriptors are reached through two literals.
 * An item's tile is Choose image area's tile kind and function, so OK opens
 * that panel, which i_menu_item_panel.c redraws with the item's choices,
 * unless the item opens its own menu page (photo_af_i.c, root OK). The
 * command dials on the tile never reach the camera's own handlers. */
#include "i_menu_items.h"
#include "features.h"
#include "feature_labels.h"
#include "inline_call.h"
#include "info_i_menu.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define HALF(a) (*(volatile unsigned short *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum { MAX_ITEMS=Z72_I_MENU_MAX_ITEMS, SLOTS=12, ROW_WORDS=7, ROW_EVENTS=15, EVENT_WORDS=4 };
enum {
    CUSTOMIZE_PAGE=0xb1850b34u, CUSTOMIZE_ROWS=0x116e1bfcu, CUSTOMIZE_MAPS=0x1171e8bcu,
    CUSTOMIZE_ROW_COUNT=39, CUSTOMIZE_VISIBLE=7, PAGE_ROWS=3, PAGE_MAPS=4, PAGE_SHAPE=5,
    /* Row 0's handler, as event 0x257 in its map; each stock row writes its own item. */
    FIRST_ROW_HANDLER=0x106c7e87u, HANDLER_EVENT=5, FIRST_ROW_ID=0x2f00u,
    /* The slot being edited (0-11) and the photo slot table {.., u16 setting at +4, ..}. */
    EDITED_SLOT=0xb1825064u, SLOT_TABLE=0x10957f54u, SLOT_ENTRY_BYTES=12, SLOT_SETTING_OFFSET=4
};
/* The f1 item table {item, name, icon, list rows} is searched by 106c1ace,
 * whose `cmp r1,#0x31` fixes the entry count; a miss returns the last entry,
 * item 58, which neither list offers. The copy keeps that fallback last, after
 * the registered items, and the count is patched to match. */
enum {
    ITEM_TABLE=0x10957fe4u, ITEM_TABLE_LITERAL=0x106c1eccu, ITEM_TABLE_COUNT=49,
    FALLBACK_ENTRY=ITEM_TABLE_COUNT-1, FALLBACK_ITEM=58, NO_ROW=0x274cu, BORROWED_ITEM=7,
    /* `cmp r1,#count` then `blt` back to the loop, as one aligned word. */
    COUNT_CHECK=0x106c1ae4u, COUNT_CHECK_CODE=0xdbf62900u,
    /* The lookup code also reaches the photo slot table just before the item table. */
    SLOT_TABLE_WORDS=(ITEM_TABLE-SLOT_TABLE)/4
};
enum { ENTRY_ITEM, ENTRY_LABEL, ENTRY_ICON, ENTRY_ROWS, ENTRY_WORDS };
/* Per-mode descriptors {mode, tiles, slot ids, 12, item list, count}; modes 0
 * and 1 share the photo list of {item, tile kind, function} entries. */
enum {
    DESCRIPTORS=0x109556ecu, DESCRIPTOR_LITERALS=2, DESCRIPTOR_WORDS=6, MODES=3, PHOTO_MODES=2,
    DESCRIPTOR_LIST=4, DESCRIPTOR_COUNT=5, PHOTO_LIST=0x10956a24u, PHOTO_LIST_COUNT=39, LIST_WORDS=3
};
static const u32 descriptor_literals[DESCRIPTOR_LITERALS]={0x10602434u,0x10603574u};
enum {
    SHOOTING_MODE=0xb25519b8u, I_MENU_PAGE=0xb20327b4u, I_MENU_ROOT=1,
    FOCUSED_TILE=0x10601e77u, GET_SETTING=0x10100491u, SET_SETTING=0x1063c7e1u, FIRST_SLOT_SETTING=0x1139u,
    DIAL_FIRST_KEY=0x41, DIAL_LAST_KEY=0x44
};

struct registered_item {
    const struct z72_i_menu_item *item;
    u32 label;
};

static struct registered_item registered[MAX_ITEMS];
static u32 registered_count;
static struct {
    u32 rows[CUSTOMIZE_ROW_COUNT+MAX_ITEMS][ROW_WORDS];
    u32 maps[CUSTOMIZE_ROW_COUNT+MAX_ITEMS];
    u32 events[MAX_ITEMS][ROW_EVENTS][EVENT_WORDS];
} customize;
static struct {
    u32 slots[SLOT_TABLE_WORDS];
    u32 entries[ITEM_TABLE_COUNT+MAX_ITEMS][ENTRY_WORDS];
} item_table;
static u32 descriptors[MODES][DESCRIPTOR_WORDS];
static u32 photo_list[PHOTO_LIST_COUNT+MAX_ITEMS][LIST_WORDS];

static void copy_words(u32 *to,const volatile u32 *from,u32 count)
{
    for (u32 i=0;i<count;++i) to[i]=from[i];
}

static u32 edited_slot_setting(void)
{
    u32 slot=(u32)(short)HALF(EDITED_SLOT);
    if (slot>=SLOTS) slot=0;
    return HALF(SLOT_TABLE+slot*SLOT_ENTRY_BYTES+SLOT_SETTING_OFFSET);
}

/* The stock row handlers end in the same setter with their own item number. */
static u32 choose(u32 index)
{
    return CALL(SET_SETTING,u32,u32,u32)(edited_slot_setting(),registered[index].item->item);
}

static u32 choose0(void) { return choose(0); }
static u32 choose1(void) { return choose(1); }
static u32 choose2(void) { return choose(2); }
static u32 choose3(void) { return choose(3); }
static u32 (*const choosers[])(void)={choose0,choose1,choose2,choose3};
_Static_assert(sizeof(choosers)/sizeof(*choosers)==MAX_ITEMS,"Every item needs a row handler");

static u32 count_check(u32 count) { return COUNT_CHECK_CODE|count; }

static const volatile u32 *photo_entry(u32 item)
{
    for (u32 i=0;i<PHOTO_LIST_COUNT;++i) {
        const volatile u32 *entry=(const volatile u32 *)PHOTO_LIST+i*LIST_WORDS;
        if (entry[0]==item) return entry;
    }
    return 0;
}

static const struct registered_item *find_item(u32 item)
{
    for (u32 i=0;i<registered_count;++i)
        if (registered[i].item->item==item) return &registered[i];
    return 0;
}

static int valid_item(const struct z72_i_menu_item *item)
{
    return item->item>=Z72_I_MENU_FIRST_ITEM && item->item<=Z72_I_MENU_LAST_ITEM &&
        item->choice_count>=2 && item->choice_count<=Z72_I_MENU_MAX_CHOICES &&
        item->current && item->select && item->value_text && !find_item(item->item);
}

static int register_items(void)
{
    u32 label=Z72_FIRST_FEATURE_LABEL;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        const struct z72_i_menu_item *item=feature->i_menu_item;
        if (item) {
            /* The row shows the feature's Setup title, so it needs one. */
            if (!feature->setup || registered_count==MAX_ITEMS || !valid_item(item) ||
                !photo_entry(BORROWED_ITEM)) return 0;
            registered[registered_count++]=(struct registered_item){item,label};
        }
        label+=z72_feature_label_count(i);
    }
    return 1;
}

static int tables_are_stock(void)
{
    const volatile u32 *page=(const volatile u32 *)CUSTOMIZE_PAGE;
    const volatile u32 *first_map=(const volatile u32 *)WORD(CUSTOMIZE_MAPS);
    const volatile u32 *fallback=(const volatile u32 *)ITEM_TABLE+FALLBACK_ENTRY*ENTRY_WORDS;
    if (page[PAGE_ROWS]!=CUSTOMIZE_ROWS || page[PAGE_MAPS]!=CUSTOMIZE_MAPS ||
        page[PAGE_SHAPE]!=((CUSTOMIZE_VISIBLE<<16)|CUSTOMIZE_ROW_COUNT) ||
        first_map[HANDLER_EVENT*EVENT_WORDS+1]!=FIRST_ROW_HANDLER ||
        WORD(ITEM_TABLE_LITERAL)!=ITEM_TABLE || WORD(COUNT_CHECK)!=count_check(ITEM_TABLE_COUNT) ||
        fallback[ENTRY_ITEM]!=FALLBACK_ITEM || fallback[ENTRY_ICON]) return 0;
    for (u32 i=0;i<DESCRIPTOR_LITERALS;++i) if (WORD(descriptor_literals[i])!=DESCRIPTORS) return 0;
    for (u32 mode=0;mode<PHOTO_MODES;++mode) {
        const volatile u32 *descriptor=(const volatile u32 *)DESCRIPTORS+mode*DESCRIPTOR_WORDS;
        if (descriptor[DESCRIPTOR_LIST]!=PHOTO_LIST || descriptor[DESCRIPTOR_COUNT]!=PHOTO_LIST_COUNT) return 0;
    }
    return 1;
}

int z72_i_menu_items_prepare(void)
{
    if (!register_items()) return 0;
    return !registered_count || tables_are_stock();
}

static void build_customize_rows(void)
{
    copy_words(customize.rows[0],(const volatile u32 *)CUSTOMIZE_ROWS,CUSTOMIZE_ROW_COUNT*ROW_WORDS);
    copy_words(customize.maps,(const volatile u32 *)CUSTOMIZE_MAPS,CUSTOMIZE_ROW_COUNT);
    const volatile u32 *first_map=(const volatile u32 *)WORD(CUSTOMIZE_MAPS);
    for (u32 i=0;i<registered_count;++i) {
        u32 *row=customize.rows[CUSTOMIZE_ROW_COUNT+i];
        copy_words(row,(const volatile u32 *)CUSTOMIZE_ROWS,ROW_WORDS);
        row[0]=registered[i].label;
        row[5]=registered[i].item->icon;
        row[6]=FIRST_ROW_ID+i;
        copy_words(customize.events[i][0],first_map,ROW_EVENTS*EVENT_WORDS);
        for (u32 event=0;event<ROW_EVENTS;++event)
            if (customize.events[i][event][1]==FIRST_ROW_HANDLER) customize.events[i][event][1]=(u32)choosers[i];
        customize.maps[CUSTOMIZE_ROW_COUNT+i]=(u32)customize.events[i];
    }
}

static void build_item_table(void)
{
    copy_words(item_table.slots,(const volatile u32 *)SLOT_TABLE,SLOT_TABLE_WORDS);
    copy_words(item_table.entries[0],(const volatile u32 *)ITEM_TABLE,FALLBACK_ENTRY*ENTRY_WORDS);
    for (u32 i=0;i<registered_count;++i) {
        u32 *entry=item_table.entries[FALLBACK_ENTRY+i];
        entry[ENTRY_ITEM]=registered[i].item->item;
        entry[ENTRY_LABEL]=registered[i].label;
        entry[ENTRY_ICON]=registered[i].item->icon;
        entry[ENTRY_ROWS]=((u32)NO_ROW<<16)|(FIRST_ROW_ID+i); /* Movie row, photo row. */
    }
    copy_words(item_table.entries[FALLBACK_ENTRY+registered_count],
        (const volatile u32 *)ITEM_TABLE+FALLBACK_ENTRY*ENTRY_WORDS,ENTRY_WORDS);
}

static void build_photo_list(void)
{
    copy_words(descriptors[0],(const volatile u32 *)DESCRIPTORS,MODES*DESCRIPTOR_WORDS);
    copy_words(photo_list[0],(const volatile u32 *)PHOTO_LIST,PHOTO_LIST_COUNT*LIST_WORDS);
    for (u32 i=0;i<registered_count;++i) {
        const volatile u32 *look=photo_entry(BORROWED_ITEM);
        u32 *entry=photo_list[PHOTO_LIST_COUNT+i];
        entry[0]=registered[i].item->item;
        entry[1]=look[1];
        entry[2]=look[2];
    }
    for (u32 mode=0;mode<PHOTO_MODES;++mode) {
        descriptors[mode][DESCRIPTOR_LIST]=(u32)photo_list;
        descriptors[mode][DESCRIPTOR_COUNT]=PHOTO_LIST_COUNT+registered_count;
    }
}

/* The copy is longer than the stock table, so the stock count stays in
 * bounds until the patched one is in place. */
static int redirect_tables(void)
{
    if (z72_inline_literal_install(ITEM_TABLE_LITERAL,ITEM_TABLE,(u32)item_table.entries)!=Z72_INLINE_READY)
        return 0;
    for (u32 i=0;i<DESCRIPTOR_LITERALS;++i)
        if (z72_inline_literal_install(descriptor_literals[i],DESCRIPTORS,(u32)descriptors)!=Z72_INLINE_READY)
            return 0;
    return 1;
}

/* Either every table knows the items or none does; a slot holding an item
 * then shows as an unknown item, as on a camera without the module. */
static void restore_tables(void)
{
    for (u32 i=0;i<DESCRIPTOR_LITERALS;++i)
        z72_inline_literal_install(descriptor_literals[i],(u32)descriptors,DESCRIPTORS);
    z72_inline_code_install(COUNT_CHECK,count_check(ITEM_TABLE_COUNT+registered_count),
        count_check(ITEM_TABLE_COUNT));
    z72_inline_literal_install(ITEM_TABLE_LITERAL,(u32)item_table.entries,ITEM_TABLE);
    registered_count=0;
}

static int count_patch_pending;

void z72_i_menu_items_publish(void)
{
    if (!registered_count) return;
    build_customize_rows();
    build_item_table();
    build_photo_list();
    __asm__ volatile("dmb sy" ::: "memory");
    if (!redirect_tables()) {
        restore_tables();
        return;
    }
    count_patch_pending=1;
}

static void publish_customize_rows(void)
{
    volatile u32 *page=(volatile u32 *)CUSTOMIZE_PAGE;
    page[PAGE_ROWS]=(u32)customize.rows;
    page[PAGE_MAPS]=(u32)customize.maps;
    page[PAGE_SHAPE]=(CUSTOMIZE_VISIBLE<<16)|(CUSTOMIZE_ROW_COUNT+registered_count);
}

/* The count patch parks the other core, which can be busy at startup, so it
 * is retried from the live pass. The f1 list offers the items only once the
 * lookup covers them all. */
void z72_i_menu_items_update(void)
{
    if (!count_patch_pending) return;
    enum z72_inline_result result=z72_inline_code_install(COUNT_CHECK,count_check(ITEM_TABLE_COUNT),
        count_check(ITEM_TABLE_COUNT+registered_count));
    if (result==Z72_INLINE_BUSY) return;
    count_patch_pending=0;
    if (result==Z72_INLINE_READY) publish_customize_rows();
    else restore_tables();
}

int z72_i_menu_items_registered(void) { return registered_count!=0; }

const struct z72_i_menu_item *z72_i_menu_items_in_tile(u32 tile)
{
    if (!registered_count || tile>=SLOTS) return 0;
    const struct registered_item *found=find_item(CALL(GET_SETTING,u32,u32)(FIRST_SLOT_SETTING+tile));
    return found ? found->item : 0;
}

u32 z72_i_menu_items_index(const struct z72_i_menu_item *item)
{
    return (u32)(find_item(item->item)-registered);
}

u32 z72_i_menu_items_name(const struct z72_i_menu_item *item)
{
    const struct registered_item *found=find_item(item->item);
    return found ? found->label : 0;
}

u32 z72_i_menu_items_first_choice_text(const struct z72_i_menu_item *item)
{
    const struct registered_item *found=find_item(item->item);
    return found ? found->label+item->first_choice_label : 0;
}

u32 z72_i_menu_items_first_tile_text(const struct z72_i_menu_item *item)
{
    const struct registered_item *found=find_item(item->item);
    return found ? found->label+item->first_tile_label : 0;
}

/* Both i menus share the tiles and the focused-tile state. */
static int tile_page_shown(void)
{
    if (WORD(SHOOTING_MODE)) return 0;
    if (z72_info_i_active()) return z72_info_i_root_shown();
    return BYTE(I_MENU_PAGE)==I_MENU_ROOT;
}

const struct z72_i_menu_item *z72_i_menu_items_focused(void)
{
    if (!tile_page_shown()) return 0;
    return z72_i_menu_items_in_tile(CALL(FOCUSED_TILE,u32,void)());
}

void z72_i_menu_items_step(const struct z72_i_menu_item *item,int forward)
{
    u32 choice=item->current();
    if (forward) choice=choice+1<item->choice_count ? choice+1 : 0;
    else choice=(choice ? choice : item->choice_count)-1;
    item->select(choice);
}

/* The tile is drawn as a camera item, so its dials must not reach that item's
 * handlers. OK and touch go on to the camera, which opens the item's panel. */
int z72_i_menu_items_consume_input(u32 key,u32 *result)
{
    if (key<DIAL_FIRST_KEY || key>DIAL_LAST_KEY) return 0;
    const struct z72_i_menu_item *item=z72_i_menu_items_focused();
    if (!item) return 0;
    z72_i_menu_items_step(item,key!=DIAL_FIRST_KEY && key!=DIAL_LAST_KEY);
    *result=0;
    return 1;
}
