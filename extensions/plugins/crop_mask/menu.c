/* SPDX-License-Identifier: MIT */
#include "crop_mask.h"
#include "setup_switch.h"
#include "icons.h"

typedef z72_u32 u32;
enum { TITLE, FIRST_CHOICE, LABEL_COUNT=FIRST_CHOICE+CROP_RATIO_COUNT };
enum { CHOICES=CROP_RATIO_COUNT, FIRST_ROW=0x2fe8u, STATUS_SLOT=298u };
_Static_assert(CHOICES>=2 && CHOICES<=6,"Native choice pages have 2 to 6 rows");

static struct {
    u32 header[6],title[24],rows[CHOICES][7],maps[CHOICES];
    u32 events[CHOICES][ROTATION_EVENTS][4],callbacks[5];
} choice;
static u32 first_label;
static z72_open_setup_choice open_choice;

static u32 choice_layout(void)
{
    /* Native choice layouts, indexed by row count minus two. */
    static const u32 layouts[]={0x1187c500u,0x1187c510u,0x1187c530u,0x1187c540u,0x1187c550u};
    return layouts[CHOICES-2];
}

/* Fallback ON/OFF icon when the right-column text slot is unavailable. */
static u32 status(void) { return crop_mask_ratio()!=CROP_OFF ? 0xd2u : 0xd1u; }

static u32 status_text_slot(void)
{
    if (!Z72_SWITCH_WORD(0xb20287b8u+12u*STATUS_SLOT)) return 0;
    Z72_SWITCH_CALL(0x10636a07u,void,const char *,u32,u32)(crop_ratios[crop_mask_ratio()].status,STATUS_SLOT,2);
    return STATUS_SLOT;
}

static void init(const u32 *page)
{
    setup_switch_page_init(page,first_label,FIRST_ROW+crop_mask_ratio());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static u32 save(u32 ratio)
{
    if (ratio==crop_mask_ratio()) return 0;
    if (!crop_mask_save(ratio)) return 1;
    z72_setup_menu_refresh_status(&crop_mask_menu);
    return 0;
}

#define PICK(n) static u32 pick##n(u32 a,u32 b,u32 c,u32 d) \
{ (void)a; (void)b; (void)c; (void)d; return save(n); }
PICK(0) PICK(1) PICK(2) PICK(3) PICK(4) PICK(5)
#undef PICK

static struct z72_menu_page bind_page(u32 text,z72_open_setup_choice opener)
{
    static const z72_menu_callback actions[]={pick0,pick1,pick2,pick3,pick4,pick5};
    _Static_assert(sizeof(actions)/sizeof(actions[0])>=CHOICES,"Every row needs a pick action");
    const u32 *stock=(const u32 *)0xb18545fcu;
    const u32 *events=(const u32 *)Z72_SWITCH_WORD(stock[4]);
    void (*copy)(void *,const void *,u32)=Z72_SWITCH_CALL(0x10360facu,void,void *,const void *,u32);
    first_label=text;
    open_choice=opener;
    copy(choice.header,stock,sizeof(choice.header));
    copy(choice.title,(const void *)stock[2],sizeof(choice.title));
    copy(choice.callbacks,(const void *)0x10969c14u,sizeof(choice.callbacks));
    choice.title[0]=text;
    choice.title[1]=1;
    choice.header[1]=choice_layout();
    choice.header[2]=(u32)choice.title;
    choice.header[3]=(u32)choice.rows;
    choice.header[4]=(u32)choice.maps;
    choice.header[5]=(CHOICES<<16)|CHOICES;
    choice.callbacks[0]=(u32)init;
    for (u32 row=0;row<CHOICES;++row) {
        u32 *item=choice.rows[row];
        copy(item,(const void *)stock[3],sizeof(choice.rows[row]));
        item[0]=text+FIRST_CHOICE+row;
        item[1]=item[2]=0xffff;
        item[6]=FIRST_ROW+row;
        choice.maps[row]=(u32)choice.events[row];
        copy(choice.events[row],events,sizeof(choice.events[row]));
        for (u32 i=0;i<ROTATION_EVENTS;++i) {
            u32 *entry=choice.events[row][i];
            if (entry[0]==0x257 || entry[0]==0x25c || entry[0]==0x27d)
                entry[1]=(u32)actions[row];
            if (entry[0]==0x252 || entry[0]==0x27f) {
                entry[1]=entry[2]=0;
                entry[3]=0x430;
            }
        }
    }
    return (struct z72_menu_page){choice.header,choice.callbacks};
}

static const unsigned short *label(u32 language,u32 offset)
{
    static const unsigned short *const title[]={u"Crop mask",u"取景遮挡",u"取景遮擋"};
    static const unsigned short *const off[]={u"OFF",u"关闭",u"關閉"};
    if (offset==TITLE) return title[language];
    u32 ratio=offset-FIRST_CHOICE;
    return ratio==CROP_OFF ? off[language] : crop_ratios[ratio].label;
}

static u32 current(void) { return crop_mask_ratio(); }
static void select_ratio(u32 ratio) { save(ratio); }
static const char *ratio_text(u32 ratio) { return crop_ratios[ratio<CROP_RATIO_COUNT ? ratio : CROP_OFF].status; }

/* Icons are bound before the i-menu item is registered. */
__attribute__((visibility("hidden"))) struct z72_i_menu_item crop_mask_i_menu_item={
    .item=Z72_I_MENU_FIRST_ITEM,
    .choice_count=CROP_RATIO_COUNT,.first_choice_label=FIRST_CHOICE,.first_tile_label=FIRST_CHOICE,
    .current=current,.select=select_ratio,.value_text=ratio_text
};

static void bind_icons(u32 first_label,u32 first_icon)
{
    (void)first_label;
    crop_mask_i_menu_item.icon=first_icon;
    crop_mask_i_menu_item.tile_icon=first_icon+1;
}
#define IMAGE(data) {0x100,sizeof(data),{0,0},data}
static const struct z72_icon_resource images[]={IMAGE(crop_mask_item),IMAGE(crop_mask_badge)};
__attribute__((visibility("hidden"))) const struct z72_menu_resources crop_mask_resources={
    .icons=sizeof(images)/sizeof(*images),.images=images,.bind=bind_icons
};

__attribute__((visibility("hidden"))) const struct z72_feature_setup crop_mask_menu={
    .group=Z72_SETUP_GROUP,.label_count=LABEL_COUNT,.label=label,
    .open=open,.value=status,.bind_page=bind_page,.value_text_slot=status_text_slot,
};
