/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "feature_labels.h"
#include "setup_switch.h"
#include "movie_menu.h"
#include "movie_options.h"

typedef z72_u32 u32;
enum {
    MOVIE_HEADER=0xb1852724u, MOVIE_PAGE=0xb2bb9d88u,
    SUBPAGE=0xb2bc2d0cu, SUBPAGE_ID=1088u, STOCK_ROWS=29, INSERT_ROW=7,
    ROOT_EVENTS=58, FIRST_ROW_ID=0x3270u
};

/* Entire root, event maps and the shared type-2 submenu slot live until power-off. */
static struct {
    u32 rows[STOCK_ROWS+Z72_FEATURE_COUNT][7],maps[STOCK_ROWS+Z72_FEATURE_COUNT];
    u32 events[Z72_FEATURE_COUNT][ROOT_EVENTS][4];
    u32 added;
    struct z72_menu_page current;
} movie;

z72_u32 z72_movie_menu_show_child(const u32 *previous,const u32 *header,const u32 *callbacks)
{
    volatile u32 *page=(volatile u32 *)SUBPAGE;
    if (page[0]!=(2u|(SUBPAGE_ID<<16)) || previous!=movie.current.header || page[10]!=(u32)previous) return 1;
    *(volatile unsigned short *)(SUBPAGE+0x16)=0;
    *(volatile unsigned short *)(SUBPAGE+0x18)=0;
    movie.current=(struct z72_menu_page){header,callbacks};
    page[4]=(u32)callbacks;
    page[10]=(u32)header;
    __asm__ volatile("dmb sy" ::: "memory");
    Z72_SWITCH_CALL(0x1063ab75u,void,u32,u32)(2,SUBPAGE_ID);
    return 0;
}

int z72_movie_menu_can_open(void)
{
    return Z72_SWITCH_WORD(SUBPAGE)==(2u|(SUBPAGE_ID<<16)) && !Z72_SWITCH_WORD(SUBPAGE+0x24) &&
           Z72_SWITCH_WORD(SUBPAGE+0x28)==(u32)movie.current.header;
}

z72_u32 z72_movie_menu_open(const u32 *header,const u32 *callbacks)
{
    if (!z72_movie_menu_can_open()) return 1;
    return z72_movie_menu_show_child(movie.current.header,header,callbacks);
}

int z72_movie_menu_prepare(void)
{
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature_setup *setup=z72_feature_registry[i]->setup;
        if (setup && setup->options &&
            ((setup->group!=Z72_MOVIE_GROUP && setup->group!=Z72_MOVIE_BOTTOM_GROUP) ||
             !z72_movie_options_valid(setup->options))) return 0;
    }
    struct z72_menu_row added[Z72_FEATURE_COUNT];
    const u32 leading=z72_features_menu_rows(Z72_MOVIE_GROUP,added);
    const u32 trailing=z72_features_menu_rows(Z72_MOVIE_BOTTOM_GROUP,added+leading);
    movie.added=leading+trailing;
    if (!movie.added) return 1;
    const u32 *root=(const u32 *)MOVIE_HEADER;
    if (Z72_SWITCH_WORD(MOVIE_PAGE)!=0xfd0002u || Z72_SWITCH_WORD(MOVIE_PAGE+0x28)!=MOVIE_HEADER ||
        root[3]!=0x11766f68u || root[4]!=0x1178a3acu || root[5]!=0x8001du ||
        Z72_SWITCH_CALL(0x1061daafu,u32,u32,u32)(2,SUBPAGE_ID)!=SUBPAGE) return 0;
    const u32 (*rows)[7]=(const u32 (*)[7])root[3];
    const u32 *maps=(const u32 *)root[4];
    if (rows[INSERT_ROW-1][0]!=0x5f9 || maps[INSERT_ROW-1]!=0x1176c51cu ||
        Z72_SWITCH_WORD(maps[INSERT_ROW-1]+16*(ROOT_EVENTS-1))!=0x31a) return 0;
    for (u32 i=0;i<11;++i) if (Z72_SWITCH_WORD(SUBPAGE+4*i)) return 0;

    void *(*copy)(void *,const void *,u32)=(void *)0x10360facu;
    for (u32 i=0;i<STOCK_ROWS;++i) {
        u32 dest=i<INSERT_ROW ? i : i+leading;
        copy(movie.rows[dest],rows[i],sizeof(rows[i]));
        movie.maps[dest]=maps[i];
    }
    for (u32 i=0;i<movie.added;++i) {
        const u32 row=i<leading ? INSERT_ROW+i : STOCK_ROWS+i;
        u32 *item=movie.rows[row];
        copy(item,rows[INSERT_ROW-1],sizeof(rows[0]));
        item[1]=item[2]=0xffff;
        item[5]=added[i].value;
        item[6]=FIRST_ROW_ID+i;
        copy(movie.events[i],(const void *)maps[INSERT_ROW-1],sizeof(movie.events[i]));
        for (u32 n=0;n<ROOT_EVENTS;++n) {
            u32 *event=movie.events[i][n];
            if (event[0]==0x257 || event[0]==0x25c || event[0]==0x270 || event[0]==0x27d) {
                event[1]=(u32)added[i].callback;
                event[3]=0x430u;
            }
        }
        movie.maps[row]=(u32)movie.events[i];
    }
    movie.current=z72_features_menu_bind(Z72_MOVIE_GROUP,movie.rows,INSERT_ROW,
                                         Z72_FIRST_FEATURE_LABEL,z72_movie_menu_open);
    if (trailing) {
        const struct z72_menu_page bottom=z72_features_menu_bind(Z72_MOVIE_BOTTOM_GROUP,movie.rows,
            STOCK_ROWS+leading,Z72_FIRST_FEATURE_LABEL,z72_movie_menu_open);
        if (!movie.current.header) movie.current=bottom;
    }
    return 1;
}

void z72_movie_menu_publish(void)
{
    if (!movie.added) return;
    volatile u32 *page=(volatile u32 *)SUBPAGE;
    page[1]=Z72_SWITCH_WORD(MOVIE_PAGE+4);
    page[4]=(u32)movie.current.callbacks;
    page[10]=(u32)movie.current.header;
    __asm__ volatile("dmb sy" ::: "memory");
    page[0]=2u|(SUBPAGE_ID<<16);
    Z72_SWITCH_WORD(MOVIE_HEADER+12)=(u32)movie.rows;
    Z72_SWITCH_WORD(MOVIE_HEADER+16)=(u32)movie.maps;
    __asm__ volatile("dmb sy" ::: "memory");
    Z72_SWITCH_WORD(MOVIE_HEADER+20)=0x80000u+STOCK_ROWS+movie.added;
}

void z72_movie_menu_row_status(u32 *cell,u32 row,u32 value)
{
    setup_set_row_status(MOVIE_PAGE,cell,row,value);
}

void z72_movie_menu_switch_status(u32 *cell,u32 row,u32 enabled)
{
    setup_switch_update_status(MOVIE_PAGE,cell,row,enabled);
}
