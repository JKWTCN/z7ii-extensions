/* SPDX-License-Identifier: MIT */
/* Setup → i menu page 2: pressing it loads page 2 into Custom Settings f1
 * Customize i menu. Returning to live view saves the edit and restores page 1;
 * pressing it again while editing does the same at once. */
#include "page2.h"

typedef z72_u32 u32;
enum { TITLE, EDITING, FAILED, LABEL_COUNT };
enum { IDLE_STATUS=0xd7u };

static u32 first_label,failed;

static u32 status(void)
{
    if (i_menu_page2_state()==PAGE2_EDITING) return first_label+EDITING;
    return failed ? first_label+FAILED : IDLE_STATUS;
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (i_menu_page2_state()==PAGE2_EDITING) failed=!i_menu_page2_finish_editing();
    else failed=!i_menu_page2_start_editing();
    z72_setup_menu_refresh_status(&i_menu_page2_menu);
    return 0;
}

static const unsigned short *label(u32 language,u32 offset)
{
    static const unsigned short *const translated[3][LABEL_COUNT]={
        {u"i menu page 2",u"Edit in f1",u"Failed"},
        {u"i菜单第2页",u"在f1中编辑",u"失败"},
        {u"i選單第2頁",u"在f1中編輯",u"失敗"},
    };
    return translated[language][offset];
}

static struct z72_menu_page bind(u32 first,z72_open_setup_choice opener)
{
    (void)opener;
    first_label=first;
    return (struct z72_menu_page){0};
}

__attribute__((visibility("hidden"))) const struct z72_feature_setup i_menu_page2_menu={
    .group=Z72_SETUP_GROUP,.label_count=LABEL_COUNT,.label=label,
    .open=open,.value=status,.bind_page=bind
};
