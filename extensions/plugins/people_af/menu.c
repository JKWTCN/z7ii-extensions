/* SPDX-License-Identifier: MIT */
#include "people.h"
#include "photo_menu.h"
#include "extension_settings.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum { PEOPLE_ENABLE_ID=0x3650u };
static u32 people_epoch;
#ifdef Z72_PEOPLE_RIDGE
/* 0x3652 and 0x3653 belong to the animal detection page. */
enum { PEOPLE_RIDGE_ID=0x3655u, EXTRA=PEOPLE_LAST-1u, ROWS=EXTRA+2u };
static int valid(u32 value) { return value<=PEOPLE_LAST; }
#else
static int valid(u32 value) { return value<=1u; }
#endif
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("PEOPLEAF",0x31464150u,valid);
static struct setup_switch_menu choice;
static z72_open_setup_choice open_choice;
static const struct z72_feature_setup people_menu;

u32 people_af_enabled_epoch(void)
{
    u32 value=__atomic_load_n(&people_epoch,__ATOMIC_ACQUIRE);
#ifdef Z72_PEOPLE_RIDGE
    return value&PEOPLE_MODE_MASK ? value : 0;
#else
    return value&1u ? value : 0;
#endif
}

static void apply(const u32 *words,u32 count)
{
    (void)count;
#ifdef Z72_PEOPLE_RIDGE
    /* The settings service serializes writers. Invalidate in-flight results
     * even when changing between enabled modes or back again. */
    u32 old=__atomic_load_n(&people_epoch,__ATOMIC_ACQUIRE);
    if ((old&PEOPLE_MODE_MASK)!=words[0]) {
        u32 next=((old&~PEOPLE_MODE_MASK)+PEOPLE_MODE_MASK+1u)|words[0];
        __atomic_store_n(&people_epoch,next,__ATOMIC_RELEASE);
    }
#else
    if (words[0]!=!!people_af_enabled_epoch()) __atomic_add_fetch(&people_epoch,1u,__ATOMIC_RELEASE);
#endif
}

static const u32 defaults[]={1};
static const struct extension_settings_profile profiles[]={
    {.file=&config,.defaults=defaults,.count=1,.apply=apply},
    {0},
};

static u32 status(void) { return people_af_enabled_epoch() ? 0xd2u : 0xd1u; }

static u32 selected_id(void)
{
    u32 epoch=people_af_enabled_epoch();
#ifdef Z72_PEOPLE_RIDGE
    u32 mode=epoch&PEOPLE_MODE_MASK;
    if (mode>=PEOPLE_RIDGE) return PEOPLE_RIDGE_ID+(mode-PEOPLE_RIDGE);
#endif
    return PEOPLE_ENABLE_ID+!epoch;
}

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],selected_id());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static u32 save(u32 value)
{
    if (!extension_settings_save(&config,value)) return 1;
    z72_photo_menu_refresh_status(&people_menu);
    return 0;
}

static u32 on(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(1);
}

static u32 off(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(0);
}

#ifdef Z72_PEOPLE_RIDGE
static u32 prototype(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(PEOPLE_RIDGE);
}

static u32 prototype_only(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(PEOPLE_RIDGE_ONLY);
}

#ifdef Z72_PEOPLE_SEARCH
static u32 search(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(PEOPLE_SEARCH);
}

static u32 face_fallback(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(PEOPLE_FACE_FALLBACK);
}
#endif

static const unsigned short *label(u32 language,u32 offset)
{
    static const unsigned short *const names[][EXTRA]={
#ifdef Z72_PEOPLE_SEARCH
        {u"Enable + eye prototype",u"Prototype eyes only",u"Prototype face + eyes",u"Proto + NN face backup"},
        {u"启用 + 眼部识别原型",u"仅眼部使用原型",u"人脸和眼部使用原型",u"原型 + 神经网络人脸后备"},
        {u"啟動 + 眼部辨識原型",u"僅眼部使用原型",u"人臉和眼部使用原型",u"原型 + 神經網路人臉備援"}
#else
        {u"Enable + eye prototype",u"Prototype only"},
        {u"启用 + 眼部识别原型",u"仅使用原型"},
        {u"啟動 + 眼部辨識原型",u"僅使用原型"}
#endif
    };
    return offset ? names[language][offset-1] : people_menu.labels[language];
}

static void add_prototype_choices(u32 text)
{
    /* Keep the native Enable/Disable rows and navigation. Clone the prepared
     * Enable map for each trial row, changing only its selection action. */
    static u32 rows[ROWS][7],maps[ROWS],events[EXTRA][ROTATION_EVENTS][4];
    const z72_menu_callback actions[]={prototype,prototype_only,
#ifdef Z72_PEOPLE_SEARCH
        search,face_fallback,
#endif
    };
    void (*copy)(void *,const void *,u32)=Z72_SWITCH_CALL(0x10360facu,void,void *,const void *,u32);
    copy(rows,choice.rows,sizeof(choice.rows));
    copy(maps,choice.maps,sizeof(choice.maps));
    for (unsigned n=0;n<EXTRA;++n) {
        copy(rows[2+n],choice.rows[0],sizeof(rows[0]));
        copy(events[n],choice.events[0],sizeof(events[n]));
        rows[2+n][0]=text+n;
        rows[2+n][6]=PEOPLE_RIDGE_ID+n;
        for (u32 i=0;i<ROTATION_EVENTS;++i)
            if (events[n][i][1]==(u32)on) events[n][i][1]=(u32)actions[n];
        maps[2+n]=(u32)events[n];
    }
    choice.header[1]=ROWS==6 ? 0x1187c550u : 0x1187c530u;
    choice.header[3]=(u32)rows;
    choice.header[4]=(u32)maps;
    choice.header[5]=(ROWS<<16)|ROWS;
}
#endif

static const struct setup_switch_menu *prepare(u32 label,u32 *status_cell,u32 row,z72_open_setup_choice opener)
{
    (void)status_cell; (void)row;
    const z72_menu_callback actions[]={on,off};
    setup_switch_prepare(&choice,PEOPLE_ENABLE_ID,actions,init);
    choice.title[0]=label;
    choice.title[1]=1;
#ifdef Z72_PEOPLE_RIDGE
    add_prototype_choices(label+1);
#endif
    open_choice=opener;
    return &choice;
}

static const struct z72_feature_setup people_menu={
    .group=Z72_PHOTO_GROUP,
    .labels={u"Enhanced face detection",u"增强人脸识别",u"增強人臉辨識"},
#ifdef Z72_PEOPLE_RIDGE
    .label_count=1+EXTRA,.label=label,
#endif
    .open=open,.value=status,.prepare=prepare
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_people_af={
    .setup=&people_menu,.settings_profiles=profiles,.prepare_hooks=people_af_ready,
    .install_hooks=people_af_install,.diagnostics=&people_af_diagnostics
};
