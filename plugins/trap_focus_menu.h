/* SPDX-License-Identifier: MIT */
/* Native choices on the combined module's shared settings page. */
enum { TRAP_MENU_ID=0x2e00, TRAP_MENU_ROWS=7, TRAP_MENU_VIEWS=4 };
static z72_u32 trap_settings;

static struct {
    z72_u32 header[6],title[24],rows[TRAP_MENU_ROWS][7],maps[TRAP_MENU_ROWS];
    z72_u32 events[TRAP_MENU_ROWS][ROTATION_EVENTS][4],callbacks[5];
} trap_views[TRAP_MENU_VIEWS];
static z72_u32 trap_view,trap_root_row,trap_root_layout[4];
static const unsigned char trap_counts[]={3,2,4,TRAP_SHOT_OPTIONS};
static const unsigned char trap_shifts[]={0,TRAP_START_SHIFT,TRAP_SHOTS_SHIFT};
static const unsigned char trap_masks[]={TRAP_ENABLED,TRAP_START_MASK,7};
static const unsigned short trap_first_choice[]={
    Z72_TEXT_TRAP_OFF,Z72_TEXT_TRAP_SHUTTER,Z72_TEXT_TRAP_ONE
};

static u32 trap_header_owned(u32 header)
{
    for (unsigned i=0;i<TRAP_MENU_VIEWS;++i)
        if (header==(u32)trap_views[i].header) return 1;
    return 0;
}

static z72_u32 trap_show(z72_u32 view)
{
    z72_u32 header=WORD(ROTATION_PAGE+0x28);
    if (view>=TRAP_MENU_VIEWS || WORD(ROTATION_PAGE)!=2 || (!trap_header_owned(header) &&
        (view || WORD(ROTATION_PAGE+0x24) ||
         (!pre_capture_menu_source(header) && !jpeg_menu_owned(header))))) return 1;
    trap_view=view;
    trap_views[0].rows[0][5]=(z72_config_current.trap_focus&TRAP_ENABLED) ? 0xd2 : 0xd1;
    HALF(ROTATION_PAGE+0x16)=0;
    HALF(ROTATION_PAGE+0x18)=0;
    WORD(ROTATION_PAGE+0x10)=(z72_u32)trap_views[view].callbacks;
    WORD(ROTATION_PAGE+0x28)=(z72_u32)trap_views[view].header;
    __asm__ volatile("dmb sy" ::: "memory");
    CALL(0x1063ab75u,void,z72_u32,z72_u32)(2,0);
    return 0;
}

static void trap_page_init(const z72_u32 *page)
{
    unsigned row=trap_root_row;
    if (trap_view)
        row=(z72_config_current.trap_focus>>trap_shifts[trap_view-1])&trap_masks[trap_view-1];
    unsigned id=TRAP_MENU_ID+8*trap_view+row;
    if (CALL(0x1063bf77u,z72_u32,void)()!=1)
        CALL(0x10638983u,void,const z72_u32 *,z72_u32)(page,id);
    CALL(0x1063ac0du,void,const z72_u32 *,z72_u32,z72_u32)(page,id,1);
}

static z72_u32 trap_open(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d)
{ (void)a; (void)b; (void)c; (void)d; trap_root_row=0; return trap_show(0); }
static z72_u32 trap_back(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d)
{ (void)a; (void)b; (void)c; (void)d; return trap_show(0); }

static z72_u32 trap_pick(z72_u32 row)
{
    if (!trap_view) { trap_root_row=row; return trap_show(row+1); }
    if (row>=trap_counts[trap_view]) return 1;
    unsigned shift=trap_shifts[trap_view-1],mask=(unsigned)trap_masks[trap_view-1]<<shift;
    struct z72_config config=z72_config_current;
    config.trap_focus=(config.trap_focus&~mask)|(row<<shift);
    z72_config_save(config);
    __atomic_store_n(&trap_settings,config.trap_focus,__ATOMIC_RELEASE);
    return trap_show(0);
}
#define TRAP_MENU_ACTION(n) \
static z72_u32 trap_pick_##n(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d) \
{ (void)a; (void)b; (void)c; (void)d; return trap_pick(n); }
TRAP_MENU_ACTION(0)
TRAP_MENU_ACTION(1)
TRAP_MENU_ACTION(2)
TRAP_MENU_ACTION(3)
TRAP_MENU_ACTION(4)
TRAP_MENU_ACTION(5)
TRAP_MENU_ACTION(6)
#undef TRAP_MENU_ACTION

static z72_u32 trap_menu_prepare(void)
{
    const z72_u32 *stock=(const z72_u32 *)0xb18545fcu;
    const z72_u32 *setup=(const z72_u32 *)Z72_SETUP_MENU;
    if (CALL(0x1061daafu,z72_u32,z72_u32,z72_u32)(2,0)!=ROTATION_PAGE ||
        WORD(SETUP_PAGE)!=0x01ed0002u || WORD(SETUP_PAGE+0x28)!=Z72_SETUP_MENU ||
        stock[0]!=0x9008 || stock[1]!=0x1187c500 || stock[2]!=0x117ccfe8 ||
        stock[3]!=0x117d4f34 || stock[4]!=0x118111bc || stock[5]!=0x20002 ||
        setup[1]!=0x1187c3d0u || setup[3]!=0x117d2e48u || setup[4]!=0x11810d08u || setup[5]!=0x8002au) return 1;
    for (unsigned i=0;i<11;++i) if (WORD(ROTATION_PAGE+4*i)) return 1;
    const z72_u32 *events=(const z72_u32 *)WORD(stock[4]);
    if (events[(ROTATION_EVENTS-1)*4]!=0x31a) return 1;
    const z72_menu_callback actions[]={trap_pick_0,trap_pick_1,trap_pick_2,trap_pick_3,
        trap_pick_4,trap_pick_5,trap_pick_6};
    const z72_u32 layouts[]={(z72_u32)trap_root_layout,stock[1],0x1187c530u,0x1187c560u};
    trap_root_layout[0]=trap_counts[0];
    if (WORD(layouts[2])!=trap_counts[2] || WORD(layouts[3])!=trap_counts[3]) return 1;
    for (unsigned i=1;i<4;++i) trap_root_layout[i]=((const z72_u32 *)setup[1])[i];
    for (unsigned view=0;view<TRAP_MENU_VIEWS;++view) {
        z72_u32 *header=trap_views[view].header,*title=trap_views[view].title;
        header[0]=view ? stock[0] : setup[0];
        header[1]=layouts[view];
        header[2]=(z72_u32)title;
        header[3]=(z72_u32)trap_views[view].rows;
        header[4]=(z72_u32)trap_views[view].maps;
        unsigned count=trap_counts[view];
        header[5]=(count<<16)|count;
        for (unsigned i=0;i<16;++i) title[i]=((const z72_u32 *)stock[2])[i];
        title[0]=Z72_TEXT_TRAP_TITLE+(view ? view-1 : 0);
        title[1]=1;
        for (unsigned row=0;row<count;++row) {
            z72_u32 *item=trap_views[view].rows[row];
            const z72_u32 *stock_row=(const z72_u32 *)(view ? stock[3] : setup[3]);
            for (unsigned col=0;col<7;++col) item[col]=stock_row[col];
            item[0]=(view ? trap_first_choice[view-1] : Z72_TEXT_TRAP_TITLE)+row;
            item[1]=item[2]=0xffff;
            item[3]=0;
            item[4]=view ? 0x1000u : 0x1001u;
            item[5]=view ? 0xffffu : 0xd7u;
            item[6]=TRAP_MENU_ID+view*8+row;
            for (unsigned i=0;i<ROTATION_EVENTS;++i) {
                z72_u32 *event=trap_views[view].events[row][i];
                for (unsigned col=0;col<4;++col) event[col]=events[i*4+col];
                if (event[0]==0x257 || event[0]==0x25c || event[0]==0x27d || event[0]==0x252) {
                    event[1]=(z72_u32)actions[row]; event[2]=0; event[3]=0x430;
                }
                if (event[0]==0x256 || event[0]==0x271 || event[0]==0x2cf || event[0]==0x27f) {
                    event[1]=view ? (z72_u32)trap_back : 0; event[2]=0; event[3]=view ? 0x430 : 0x431;
                }
            }
            trap_views[view].maps[row]=(z72_u32)trap_views[view].events[row];
        }
        for (unsigned i=0;i<5;++i) trap_views[view].callbacks[i]=WORD(0x10969c14u+4*i);
        trap_views[view].callbacks[0]=(z72_u32)trap_page_init;
    }
    return 0;
}
