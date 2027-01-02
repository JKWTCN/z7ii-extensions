/* SPDX-License-Identifier: MIT */
#include "status_icons.h"

static u32 label_base,icon_base,claimed_key;

enum {
    LBL_LOG12=0, LBL_MOV8, LBL_MP48,
    LBL_TONE, LBL_OFF, LBL_NLOG, LBL_L3G10, LBL_SLOG3, LBL_FLOG2,
    LBL_SPLIT, LBL_SINGLE, LBL_GB4, LBL_GB8, LBL_GB16, LBL_GB32,
    LBL_OK_CONFIRM,
    LBL_HELP_LOG,
    LABEL_COUNT
};
enum { SPLIT_COUNT=5u, CURVE_COUNT=4u, TONE_CHOICES=5u };

static const unsigned short *menu_label(u32 language,u32 label)
{
    static const unsigned short *const names[3][LABEL_COUNT]={
        {u"12-bit Log (NLC)",u"H.264 8-bit (MOV)",u"H.264 8-bit (MP4)",
         u"Tone mode",u"OFF",u"N-Log",u"Log3G10",u"S-Log3",u"F-Log2",
         u"File splitting (GiB)",u"No splitting",u"4 GiB",u"8 GiB",u"16 GiB",u"32 GiB",
         u"OK",
         u"Press right for Tone mode (OFF, N-Log, Log3G10, S-Log3, F-Log2). Press OK to enable 12-bit Log (NLC)."},
        {u"12\u4f4d Log (NLC)",u"H.264 8\u4f4d (MOV)",u"H.264 8\u4f4d (MP4)",
         u"\u8272\u8c03\u6a21\u5f0f",u"OFF",u"N-Log",u"Log3G10",u"S-Log3",u"F-Log2",
         u"\u6587\u4ef6\u5206\u6bb5 (GiB)",u"\u4e0d\u5206\u6bb5",u"4 GiB",u"8 GiB",u"16 GiB",u"32 GiB",
         u"\u786e\u5b9a",
         u"\u6309\u53f3\u65b9\u5411\u952e\u9009\u62e9\u8272\u8c03\u6a21\u5f0f\uff0c\u6309 OK \u542f\u7528 12\u4f4d Log (NLC) \u5f55\u5236\u3002"},
        {u"12\u4f4d\u5143 Log (NLC)",u"H.264 8\u4f4d\u5143 (MOV)",u"H.264 8\u4f4d\u5143 (MP4)",
         u"\u8272\u8abf\u6a21\u5f0f",u"OFF",u"N-Log",u"Log3G10",u"S-Log3",u"F-Log2",
         u"\u6a94\u6848\u5206\u6bb5 (GiB)",u"\u4e0d\u5206\u6bb5",u"4 GiB",u"8 GiB",u"16 GiB",u"32 GiB",
         u"\u78ba\u5b9a",
         u"\u6309\u53f3\u65b9\u5411\u9375\u9078\u64c7\u8272\u8abf\u6a21\u5f0f\uff0c\u6309 OK \u555f\u7528 12\u4f4d\u5143 Log (NLC) \u9304\u88fd\u3002"},
    };
    return names[language][label];
}

/* bit 0: enable, bits 1..3: split choice (0..4),
 * bits 4..5: 0=Log3G10, 1=N-Log, 2=S-Log3, 3=F-Log2 */
static int valid_choice(u32 value)
{
    return ((value>>1)&7u)<SPLIT_COUNT && !(value&~0x3fu);
}
static struct extension_settings_file settings=Z72_EXTENSION_SETTINGS("LOG3G10",0x3147334cu,valid_choice);

static int enabled(void) { return load(&l3g10_done_enabled)!=0; }

/* Stock Frame size/frame rate presets (0x106308cd):
 * 0..4 = 4K (60..24p), 5..8 = 1080p (120..50p),
 * 9..11 = 1080p (30p/25p/24p), 12..14 = 1080p slow-motion (100/120fps sensor). */
static u32 movie_size_preset(void)
{
    u32 (*const setting)(u32)=CALL(0x1063c7d5u,u32,u32);
    const u32 rate=(unsigned char)setting(0xc02u);
    const u32 size=(unsigned char)setting(0xc01u);
    const u32 slow=(unsigned char)setting(0xc03u);
    return CALL(0x106308cdu,u32,u32,u32,u32)(rate,size,slow);
}

static int log_mode_allowed(void)
{
    const u32 preset=movie_size_preset();
    return preset>=9u && preset<=11u && !z72_movie_mode_claimed(Z72_MOVIE_OPEN_GATE);
}

static int enable_capture(void)
{
    /* Log, N-Log and RAW own the same exclusive encoder / capture resource. */
    if (encoder_pending || !z72_movie_mode_claim(Z72_MOVIE_LOG3G10)) {
        publish(&enable_err,2u);
        return 0;
    }
    if (z72_raw_input_install()!=Z72_INLINE_READY) {
        publish(&enable_err,3u);
        goto failed;
    }
    if (!start_worker(&producer,capture_worker,1u) ||
        !start_worker(&writer,card_worker,2u)) {
        publish(&enable_err,4u);
        goto failed;
    }
    if (!install()) {
        publish(&enable_err,5u);
        goto failed;
    }
    updates=previous=stable=0;
    publish(&table_match,0);
    publish(&wait_count,0);
    publish(&failed,0);
    publish(&enable_err,0);
    publish(&stage,WARM);
    publish(&l3g10_done_enabled,1);
    return 1;
failed:
    z72_movie_mode_release(Z72_MOVIE_LOG3G10);
    return 0;
}

static int disable_capture(void)
{
    if (encoder_pending || !uninstall()) return 0;
    publish(&stage,IDLE);
    z72_movie_mode_release(Z72_MOVIE_LOG3G10);
    return 1;
}

/* lut_override: 0=N-Log, 1=Log3G10, 2=S-Log3, 3=F-Log2 */
static u32 decode_curve(u32 saved)
{
    static const unsigned char map[4]={1u,0u,2u,3u};
    if (!LOG3G10_LUT_CALIBRATED) return 0u;
    return map[(saved>>4)&3u];
}

static u32 encode_curve(u32 curve)
{
    static const unsigned char map[4]={1u,0u,2u,3u};
    return (curve<=3u ? (u32)map[curve] : 1u)<<4;
}

static void load_choice(void)
{
    const int saved=extension_settings_select(&settings);
    if (saved<0) return;
    publish(&split_choice,((u32)saved>>1)&7u);
    publish(&lut_override,decode_curve((u32)saved));
    if ((saved&1) && log_mode_allowed()) {
        if (WORD(GRAPH+4u) || BYTE(0xb1811788u) || BYTE(0xb181176cu)) {
            publish(&enable_err,1u);
            publish(&deferred_enable,1u);
        } else if (!enable_capture() && load(&enable_err)!=2u) {
            publish(&deferred_enable,1u);
        }
    }
}

static int save_state(int on,u32 curve,u32 split);

static void disable_if_unsupported(void)
{
    if (log_mode_allowed()) return;
    publish(&deferred_enable,0);
    if (enabled() && load(&session)==OFF && !WORD(GRAPH+4u))
        save_state(0,load(&lut_override),load(&split_choice));
}

static void try_deferred_enable(void)
{
    if (!log_mode_allowed()) {
        disable_if_unsupported();
        return;
    }
    if (!load(&deferred_enable)) return;
    if (enabled()) {
        publish(&deferred_enable,0);
        return;
    }
    if (load(&session)!=OFF || WORD(GRAPH+4u) || BYTE(0xb1811788u) || BYTE(0xb181176cu))
        return;
    publish(&deferred_enable,0);
    enable_capture();
}

static int save_state(int on,u32 curve,u32 split)
{
    if (curve>=CURVE_COUNT || split>=SPLIT_COUNT) return 0;
    if (on && !log_mode_allowed()) return 0;
    if (!LOG3G10_LUT_CALIBRATED) curve=0u;
    const int toggle=on!=enabled();
    publish(&deferred_enable,0);
    if (load(&session)!=OFF || WORD(GRAPH+4u) || BYTE(0xb1811788u) || BYTE(0xb181176cu)) {
        publish(&enable_err,1u);
        return 0;
    }
    if (toggle && !(on ? enable_capture() : disable_capture())) {
        if (!on && !load(&enable_err)) publish(&enable_err,5u);
        return 0;
    }
    const u32 encoded=encode_curve(curve)|(split<<1)|(u32)(on!=0);
    if (!extension_settings_save(&settings,encoded)) {
        if (toggle) {
            if (on) disable_capture();
            else enable_capture();
        }
        publish(&enable_err,6u);
        return 0;
    }
    publish(&enable_err,0);
    publish(&split_choice,split);
    publish(&lut_override,curve);
    return 1;
}

/* Consume the physical REC edge before C 1.70 can switch graph 6 to
 * native MOV capture. Retain the key through release, including a hold. */
static void clear_raw_key(u32 *packet,u32 offset,u32 mask)
{
    u32 *group=packet+offset/4u;
    for (u32 i=0;i<5u;++i) group[i]&=~mask;
}

static void input(u32 packet)
{
    enum { REC=4, MONITOR_OFF=0x2cu, MONITOR_MASK=0x00040000u };
    if (packet && load(&l3g10_done_enabled))
        clear_raw_key((u32 *)packet,MONITOR_OFF,MONITOR_MASK);
    const int down=z72_f2_held(packet,REC);
    const int press=z72_f2_pressed(packet,REC);
    if (!claimed_key) {
        if (!press || !enabled() || !log_mode_allowed()) return;
        if (WORD(0xb25519b8u)!=1u || BYTE(0xb1811788u) ||
            BYTE(0xb181176cu) || WORD(0xb202f728u)!=0xb1821b1cu ||
            (BYTE(0xb1824f0cu)>=1u && BYTE(0xb1824f0cu)<=3u) ||
            (BYTE(0xb1828174u)>=1u && BYTE(0xb1828174u)<=3u)) return;
        const u32 state=load(&session);
        if (state==OPENING || state==RUNNING) stop_stream(USER);
        else if (state==OFF && load(&stage)==WARM && load(&range_active) && bound() &&
                 !encoder_pending && !WORD(0xb26b38c8u)) {
            publish(&failed,0);
            publish(&stop_reason,0);
            publish(&session,OPENING);
        }
    }
    claimed_key=down;
    z72_f2_clear_key((u32 *)packet,REC);
}

enum {
    ICON_VAL_NLOG=12u,
    ICON_GUIDE_TONE=16u, ICON_GUIDE_OK=17u,
    TOTAL_ICONS=18u
};

static u32 curve_badge(void)
{
    if (!enabled() || !log_mode_allowed()) return Z72_VALUE_OFF;
    const u32 curve=load(&lut_override);
    return icon_base+ICON_VAL_NLOG+(curve<CURVE_COUNT ? curve : 0u);
}

static u32 split_status(void)
{
    const u32 split=load(&split_choice);
    if (!split) return Z72_VALUE_OFF;
    if (split<3u) return z72_value_digit(2u<<split);
    if (split==3u) return Z72_VALUE_16;
    const u32 image=z72_value_picture_id(Z72_PICTURE_32);
    return image ? image : Z72_VALUE_NONE;
}

/* ZR-style Movie file type (page 0x104) + right-key Tone mode & File splitting. */
enum {
    FT_MOVIE_PAGE=0xb2bb9d88u, FT_MOVIE_CALLBACKS=0x1096824cu,
    FT_PAGE=0xb2bb9ebcu, FT_HEADER=0xb18527ccu, FT_CALLBACKS=0x109682b0u,
    FT_STOCK_ROWS=0x11767534u, FT_STOCK_MAPS=0x1178a480u,
    FT_CHOICE_HEADER=0xb18545fcu, FT_CHOICE_CALLBACKS=0x10969c14u,
    FT_EVENTS=16u, FT_ROWS=4u, SUB_ROWS=5u,
    FT_LOG_ID=0x3290u, FT_MOV_ID=0x1b05u, FT_MP4_ID=0x1b06u, FT_SPLIT_ID=0x329au,
    TONE_FIRST_ID=0x3291u, SPLIT_FIRST_ID=0x329bu
};

struct zr_subpage {
    u32 header[6], title[24], rows[SUB_ROWS][7], maps[SUB_ROWS], events[SUB_ROWS][FT_EVENTS][4];
};

static struct {
    u32 ft_layout[4], sub_layout[4];
    u32 ft_title[7][8];
    u32 rows[FT_ROWS][7], maps[FT_ROWS], events[FT_ROWS][FT_EVENTS][4];
    u32 callbacks[5], movie_callbacks[5];
    void (*prev_movie_value)(const u32 *);
    struct zr_subpage tone, split;
    u32 sub_callbacks[5];
    int in_split;
} zr_menu;

static void copy_mem(void *dst,const void *src,u32 bytes)
{
    CALL(0x10360facu,void,void *,const void *,u32)(dst,src,bytes);
}

static void ft_movie_value(const u32 *page)
{
    disable_if_unsupported();
    if (zr_menu.prev_movie_value) zr_menu.prev_movie_value(page);
    if (!enabled() || !log_mode_allowed() || !page[9]) return;
    const int row=CALL(0x10638957u,int,const u32 *,u32)(page,0x1b04u);
    if (row<0) return;
    const u32 widget=CALL(0x1063466du,u32,u32,u32,u32)(page[9],(u32)row,0u);
    if (widget) CALL(0x106361cdu,void,u32,u32)(widget,curve_badge());
}

static void ft_page_init(const u32 *page)
{
    disable_if_unsupported();
    const int allowed=log_mode_allowed();
    const u32 badge=curve_badge();
    const u32 split_val=split_status();
    zr_menu.rows[0][5]=badge;
    zr_menu.rows[3][5]=split_val;
    if (page[9]) {
        const u32 w0=CALL(0x1063466du,u32,u32,u32,u32)(page[9],0u,0u);
        if (w0) CALL(0x106361cdu,void,u32,u32)(w0,badge);
        const u32 w3=CALL(0x1063466du,u32,u32,u32,u32)(page[9],3u,0u);
        if (w3) CALL(0x106361cdu,void,u32,u32)(w3,split_val);
    }
    /* Native grey-out/unselectable flag: r2=1 disables row, r2=0 enables row. */
    CALL(0x1063ad1bu,void,const u32 *,u32,u32)(page,FT_LOG_ID,allowed ? 0u : 1u);
    const u32 active_id=(allowed && enabled()) ? FT_LOG_ID :
        (CALL(0x1063c7d5u,u32,u32)(0xc05u)==1u ? FT_MP4_ID : FT_MOV_ID);
    if (CALL(0x1063bf77u,u32,void)()!=1u || !allowed)
        CALL(0x10638983u,void,const u32 *,u32)(page,active_id);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,FT_LOG_ID,active_id==FT_LOG_ID);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,FT_MOV_ID,active_id==FT_MOV_ID);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,FT_MP4_ID,active_id==FT_MP4_ID);
}

static void sub_page_init(const u32 *page)
{
    if (zr_menu.in_split) {
        const u32 split=load(&split_choice);
        const u32 id=SPLIT_FIRST_ID+(split<SPLIT_COUNT ? split : 0u);
        if (CALL(0x1063bf77u,u32,void)()!=1u)
            CALL(0x10638983u,void,const u32 *,u32)(page,id);
        for (u32 i=0;i<SPLIT_COUNT;++i)
            CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,SPLIT_FIRST_ID+i,SPLIT_FIRST_ID+i==id);
        return;
    }
    const u32 curve=load(&lut_override);
    const u32 sel=enabled() ? (1u+(curve<CURVE_COUNT ? curve : 0u)) : 0u;
    const u32 active_id=TONE_FIRST_ID+sel;
    if (CALL(0x1063bf77u,u32,void)()!=1u)
        CALL(0x10638983u,void,const u32 *,u32)(page,active_id);
    for (u32 i=0;i<TONE_CHOICES;++i)
        CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,TONE_FIRST_ID+i,TONE_FIRST_ID+i==active_id);
}

static u32 open_tone_mode(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (!log_mode_allowed() || !z72_setup_menu_can_open()) return 1u;
    zr_menu.in_split=0;
    return z72_setup_menu_open(zr_menu.tone.header,zr_menu.sub_callbacks);
}

static u32 open_split_page(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (!z72_setup_menu_can_open()) return 1u;
    zr_menu.in_split=1;
    return z72_setup_menu_open(zr_menu.split.header,zr_menu.sub_callbacks);
}

static u32 pick_log(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (!log_mode_allowed()) return 1u;
    return save_state(1,load(&lut_override),load(&split_choice)) ? 0u : 1u;
}

static u32 pick_mov(u32 a,u32 b,u32 c,u32 d)
{
    if (enabled() && !save_state(0,load(&lut_override),load(&split_choice))) return 1u;
    return CALL(0x10594245u,u32,u32,u32,u32,u32)(a,b,c,d);
}

static u32 pick_mp4(u32 a,u32 b,u32 c,u32 d)
{
    if (enabled() && !save_state(0,load(&lut_override),load(&split_choice))) return 1u;
    return CALL(0x1059424fu,u32,u32,u32,u32,u32)(a,b,c,d);
}

static u32 pick_off(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save_state(0,load(&lut_override),load(&split_choice)) ? 0u : 1u;
}

static u32 pick_curve(u32 curve)
{
    if (!log_mode_allowed()) return 1u;
    return save_state(1,curve,load(&split_choice)) ? 0u : 1u;
}

static u32 pick_split(u32 split)
{
    return save_state(enabled(),load(&lut_override),split) ? 0u : 1u;
}

#define PICK_CURVE(n) static u32 pick_curve_##n(u32 a,u32 b,u32 c,u32 d) \
{ (void)a; (void)b; (void)c; (void)d; return pick_curve(n); }
PICK_CURVE(0) PICK_CURVE(1) PICK_CURVE(2) PICK_CURVE(3)
#undef PICK_CURVE

#define PICK_SPLIT(n) static u32 pick_split_##n(u32 a,u32 b,u32 c,u32 d) \
{ (void)a; (void)b; (void)c; (void)d; return pick_split(n); }
PICK_SPLIT(0) PICK_SPLIT(1) PICK_SPLIT(2) PICK_SPLIT(3) PICK_SPLIT(4)
#undef PICK_SPLIT

static void build_subpage(struct zr_subpage *page,u32 title_offset,const u32 labels[SUB_ROWS],
                          const z72_menu_callback actions[SUB_ROWS],u32 first_id)
{
    const u32 *stock=(const u32 *)FT_CHOICE_HEADER;
    copy_mem(page->header,stock,sizeof(page->header));
    copy_mem(page->title,(const void *)stock[2],sizeof(page->title));
    page->title[0]=label_base+title_offset;
    page->title[1]=1u;
    page->header[1]=(u32)zr_menu.sub_layout; /* Top-aligned, left-text layout. */
    page->header[2]=(u32)page->title;
    page->header[3]=(u32)page->rows;
    page->header[4]=(u32)page->maps;
    page->header[5]=(SUB_ROWS<<16)|SUB_ROWS;
    const void *ev_tpl=(const void *)WORD(stock[4]);
    for (u32 i=0;i<SUB_ROWS;++i) {
        u32 *row=page->rows[i];
        row[0]=label_base+labels[i];
        row[1]=row[2]=0xffffu;
        row[3]=0u;
        row[4]=0x1000u;
        row[5]=0xffffu;
        row[6]=first_id+i;
        page->maps[i]=(u32)page->events[i];
        copy_mem(page->events[i],ev_tpl,sizeof(page->events[i]));
        for (u32 n=0;n<FT_EVENTS;++n) {
            u32 *e=page->events[i][n];
            if (e[0]==0x257u || e[0]==0x25cu || e[0]==0x27du) {
                e[1]=(u32)actions[i]; e[2]=0u; e[3]=0x431u;
            } else if (e[0]==0x256u || e[0]==0x271u || e[0]==0x2cfu) {
                e[1]=0u; e[2]=0u; e[3]=0x431u;
            } else if (e[0]==0x252u || e[0]==0x27fu) {
                e[1]=0u; e[2]=0u; e[3]=0x430u;
            }
        }
    }
}

static u32 menu_xy(u32 x,u32 y) { return (y<<16)|x; }

static int ft_prepare_hooks(void)
{
    const u32 *hdr=(const u32 *)FT_HEADER;
    const u32 *stock_choice=(const u32 *)FT_CHOICE_HEADER;
    if (WORD(FT_PAGE)!=0x01040002u || WORD(FT_PAGE+0x10u)!=FT_CALLBACKS ||
        WORD(FT_PAGE+0x28u)!=FT_HEADER ||
        hdr[0]!=0x1008u || hdr[1]!=0x1187c500u || hdr[2]!=0x11765208u ||
        hdr[3]!=FT_STOCK_ROWS || hdr[4]!=FT_STOCK_MAPS || hdr[5]!=0x20002u ||
        WORD(FT_MOVIE_PAGE)!=0xfd0002u || WORD(FT_MOVIE_PAGE+0x10u)!=FT_MOVIE_CALLBACKS ||
        WORD(FT_MOVIE_CALLBACKS+16u)!=0x10595c61u ||
        stock_choice[0]!=0x9008u || stock_choice[4]!=0x118111bcu) return 0;

    const u32 (*stock_rows)[7]=(const u32 (*)[7])FT_STOCK_ROWS;
    const u32 *stock_maps=(const u32 *)FT_STOCK_MAPS;
    const u32 (*ev_mov)[4]=(const u32 (*)[4])stock_maps[0];
    const u32 (*ev_mp4)[4]=(const u32 (*)[4])stock_maps[1];
    if (stock_rows[0][6]!=FT_MOV_ID || stock_rows[1][6]!=FT_MP4_ID ||
        ev_mov[FT_EVENTS-1u][0]!=0x31au || ev_mp4[FT_EVENTS-1u][0]!=0x31au) return 0;

    /* Top-aligned left-text + right-value-badge layout (cloned from Movie Shooting Menu 0x1187c3d0). */
    copy_mem(zr_menu.ft_layout,(const void *)WORD(0xb1852724u+4u),sizeof(zr_menu.ft_layout));
    zr_menu.ft_layout[0]=FT_ROWS;
    copy_mem(zr_menu.sub_layout,zr_menu.ft_layout,sizeof(zr_menu.sub_layout));
    zr_menu.sub_layout[0]=SUB_ROWS;

    /* Movie file type chrome: stock heading + back icon + ZR-style bottom guide pills
     * ([► Tone mode] and [OK]) over the original black bottom area. */
    const u32 (*stock_title)[8]=(const u32 (*)[8])0x11765208u;
    copy_mem(zr_menu.ft_title[0],stock_title[0],sizeof(zr_menu.ft_title[0]));
    copy_mem(zr_menu.ft_title[1],stock_title[1],sizeof(zr_menu.ft_title[1]));
    /* Pill 1: [► Tone mode] background+icon (216x42) + native text */
    zr_menu.ft_title[2][0]=icon_base+ICON_GUIDE_TONE;
    zr_menu.ft_title[2][1]=4u;
    zr_menu.ft_title[2][4]=menu_xy(348u,430u);
    zr_menu.ft_title[2][5]=menu_xy(564u,472u);
    zr_menu.ft_title[2][6]=1u;
    zr_menu.ft_title[2][7]=0x06700000u;
    copy_mem(zr_menu.ft_title[3],stock_title[0],sizeof(zr_menu.ft_title[3]));
    zr_menu.ft_title[3][0]=label_base+LBL_TONE;
    zr_menu.ft_title[3][1]=1u;
    zr_menu.ft_title[3][4]=menu_xy(392u,432u);
    zr_menu.ft_title[3][5]=menu_xy(560u,470u);
    zr_menu.ft_title[3][7]=0x06710000u;
    /* Pill 2: [OK] background+icon (124x42) + native text */
    zr_menu.ft_title[4][0]=icon_base+ICON_GUIDE_OK;
    zr_menu.ft_title[4][1]=4u;
    zr_menu.ft_title[4][4]=menu_xy(576u,430u);
    zr_menu.ft_title[4][5]=menu_xy(700u,472u);
    zr_menu.ft_title[4][6]=1u;
    zr_menu.ft_title[4][7]=0x06720000u;
    copy_mem(zr_menu.ft_title[5],stock_title[0],sizeof(zr_menu.ft_title[5]));
    zr_menu.ft_title[5][0]=label_base+LBL_OK_CONFIRM;
    zr_menu.ft_title[5][1]=1u;
    zr_menu.ft_title[5][4]=menu_xy(620u,432u);
    zr_menu.ft_title[5][5]=menu_xy(696u,470u);
    zr_menu.ft_title[5][7]=0x06730000u;
    /* Terminator */
    zr_menu.ft_title[6][6]=1u;
    zr_menu.ft_title[6][7]=1u;

    /* Row 0: 12-bit Log (NLC) with right-side Tone mode badge & Right-key submenu. */
    copy_mem(zr_menu.rows[0],stock_rows[0],sizeof(zr_menu.rows[0]));
    zr_menu.rows[0][0]=label_base+LBL_LOG12;
    zr_menu.rows[0][1]=label_base+LBL_HELP_LOG;
    zr_menu.rows[0][2]=label_base+LBL_LOG12;
    zr_menu.rows[0][4]=0x1001u;
    zr_menu.rows[0][5]=curve_badge();
    zr_menu.rows[0][6]=FT_LOG_ID;
    copy_mem(zr_menu.events[0],ev_mov,sizeof(zr_menu.events[0]));
    for (u32 n=0;n<FT_EVENTS;++n) {
        u32 *e=zr_menu.events[0][n];
        if (e[0]==0x257u || e[0]==0x270u) {
            e[1]=(u32)open_tone_mode; e[2]=0u; e[3]=0x430u;
        } else if (e[0]==0x25cu || e[0]==0x27du) {
            e[1]=(u32)pick_log; e[2]=0u; e[3]=0x431u;
        }
    }
    zr_menu.maps[0]=(u32)zr_menu.events[0];

    /* Row 1: H.264 8-bit (MOV) — stock 8-bit MOV, disables 12-bit Log. */
    copy_mem(zr_menu.rows[1],stock_rows[0],sizeof(zr_menu.rows[1]));
    zr_menu.rows[1][0]=label_base+LBL_MOV8;
    copy_mem(zr_menu.events[1],ev_mov,sizeof(zr_menu.events[1]));
    for (u32 n=0;n<FT_EVENTS;++n) {
        u32 *e=zr_menu.events[1][n];
        if (e[0]==0x257u || e[0]==0x25cu || e[0]==0x27du) {
            e[1]=(u32)pick_mov; e[2]=0u; e[3]=0x431u;
        }
    }
    zr_menu.maps[1]=(u32)zr_menu.events[1];

    /* Row 2: H.264 8-bit (MP4) — stock 8-bit MP4, disables 12-bit Log. */
    copy_mem(zr_menu.rows[2],stock_rows[1],sizeof(zr_menu.rows[2]));
    zr_menu.rows[2][0]=label_base+LBL_MP48;
    copy_mem(zr_menu.events[2],ev_mp4,sizeof(zr_menu.events[2]));
    for (u32 n=0;n<FT_EVENTS;++n) {
        u32 *e=zr_menu.events[2][n];
        if (e[0]==0x257u || e[0]==0x25cu || e[0]==0x27du) {
            e[1]=(u32)pick_mp4; e[2]=0u; e[3]=0x431u;
        }
    }
    zr_menu.maps[2]=(u32)zr_menu.events[2];

    /* Row 3: File splitting (GiB) directly in Movie file type menu. */
    copy_mem(zr_menu.rows[3],stock_rows[0],sizeof(zr_menu.rows[3]));
    zr_menu.rows[3][0]=label_base+LBL_SPLIT;
    zr_menu.rows[3][1]=zr_menu.rows[3][2]=0xffffu;
    zr_menu.rows[3][4]=0x1001u;
    zr_menu.rows[3][5]=Z72_VALUE_OFF;
    zr_menu.rows[3][6]=FT_SPLIT_ID;
    copy_mem(zr_menu.events[3],ev_mov,sizeof(zr_menu.events[3]));
    for (u32 n=0;n<FT_EVENTS;++n) {
        u32 *e=zr_menu.events[3][n];
        if (e[0]==0x257u || e[0]==0x25cu || e[0]==0x270u || e[0]==0x27du) {
            e[1]=(u32)open_split_page; e[2]=0u; e[3]=0x430u;
        }
    }
    zr_menu.maps[3]=(u32)zr_menu.events[3];

    copy_mem(zr_menu.callbacks,(const void *)FT_CALLBACKS,sizeof(zr_menu.callbacks));
    zr_menu.callbacks[0]=(u32)ft_page_init;

    /* Tone mode sequence: OFF / N-Log / Log3G10 / S-Log3 / F-Log2 */
    static const u32 tone_labels[SUB_ROWS]={LBL_OFF,LBL_NLOG,LBL_L3G10,LBL_SLOG3,LBL_FLOG2};
    static const z72_menu_callback tone_actions[SUB_ROWS]={
        pick_off,pick_curve_0,pick_curve_1,pick_curve_2,pick_curve_3
    };
    static const u32 split_labels[SUB_ROWS]={LBL_SINGLE,LBL_GB4,LBL_GB8,LBL_GB16,LBL_GB32};
    static const z72_menu_callback split_actions[SUB_ROWS]={
        pick_split_0,pick_split_1,pick_split_2,pick_split_3,pick_split_4
    };
    build_subpage(&zr_menu.tone,LBL_TONE,tone_labels,tone_actions,TONE_FIRST_ID);
    build_subpage(&zr_menu.split,LBL_SPLIT,split_labels,split_actions,SPLIT_FIRST_ID);
    copy_mem(zr_menu.sub_callbacks,(const void *)FT_CHOICE_CALLBACKS,sizeof(zr_menu.sub_callbacks));
    zr_menu.sub_callbacks[0]=(u32)sub_page_init;
    return 1;
}

static void ft_install_hooks(void)
{
    WORD(FT_HEADER+4u)=(u32)zr_menu.ft_layout;
    WORD(FT_HEADER+8u)=(u32)zr_menu.ft_title;
    WORD(FT_HEADER+12u)=(u32)zr_menu.rows;
    WORD(FT_HEADER+16u)=(u32)zr_menu.maps;
    __asm__ volatile("dmb sy" ::: "memory");
    WORD(FT_HEADER+20u)=(FT_ROWS<<16)|FT_ROWS;
    WORD(FT_PAGE+0x10u)=(u32)zr_menu.callbacks;

    /* Chain MOVIE_PAGE callbacks[4] so Open Gate's 0x1967 override stays intact. */
    const u32 *cur_cb=(const u32 *)WORD(FT_MOVIE_PAGE+0x10u);
    copy_mem(zr_menu.movie_callbacks,cur_cb,sizeof(zr_menu.movie_callbacks));
    zr_menu.prev_movie_value=(void (*)(const u32 *))cur_cb[4];
    zr_menu.movie_callbacks[4]=(u32)ft_movie_value;
    __asm__ volatile("dmb sy" ::: "memory");
    WORD(FT_MOVIE_PAGE+0x10u)=(u32)zr_menu.movie_callbacks;
}

static void bind_resources(u32 label,u32 icon)
{
    label_base=label;
    icon_base=icon;
}

static u32 icon(void)
{
    if (!enabled() || !log_mode_allowed()) return 0;
    const u32 curve=load(&lut_override);
    const u32 base=icon_base+3u*(curve<CURVE_COUNT ? curve : 0u);
    const u32 state=load(&session);
    if (recording_live()) return base+1u;
    if (state!=OFF || load(&failed) || (load(&range_active) && load(&stage)!=WARM))
        return base+2u;
    return load(&range_active) && load(&stage)==WARM && bound() ? base : 0;
}

static const struct z72_icon_resource images[TOTAL_ICONS]={
    {0,sizeof(nlg_white),{0,0},nlg_white},
    {0,sizeof(nlg_red),{0,0},nlg_red},
    {0,sizeof(nlg_amber),{0,0},nlg_amber},
    {0,sizeof(b3g0_white),{0,0},b3g0_white},
    {0,sizeof(b3g0_red),{0,0},b3g0_red},
    {0,sizeof(b3g0_amber),{0,0},b3g0_amber},
    {0,sizeof(slg_white),{0,0},slg_white},
    {0,sizeof(slg_red),{0,0},slg_red},
    {0,sizeof(slg_amber),{0,0},slg_amber},
    {0,sizeof(flg_white),{0,0},flg_white},
    {0,sizeof(flg_red),{0,0},flg_red},
    {0,sizeof(flg_amber),{0,0},flg_amber},
    {0x100,sizeof(tone_val_nlog),{0,0},tone_val_nlog},
    {0x100,sizeof(tone_val_3g10),{0,0},tone_val_3g10},
    {0x100,sizeof(tone_val_slog),{0,0},tone_val_slog},
    {0x100,sizeof(tone_val_flog),{0,0},tone_val_flog},
    {0,sizeof(guide_tone_pill),{0,0},guide_tone_pill},
    {0,sizeof(guide_ok_pill),{0,0},guide_ok_pill},
};
static const struct z72_menu_resources resources={
    .labels=LABEL_COUNT,.icons=TOTAL_ICONS,.label=menu_label,.images=images,
    .bind=bind_resources,.help=LBL_HELP_LOG,
};

static void collect(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"enabled",enabled());
    z72_diagnostics_u32(log,"enable_err",load(&enable_err));
    z72_diagnostics_u32(log,"deferred_enable",load(&deferred_enable));
    z72_diagnostics_u32(log,"lut_override",load(&lut_override));
    z72_diagnostics_u32(log,"table_match",load(&table_match));
    z72_diagnostics_u32(log,"fps",active_fps());
    z72_diagnostics_u32(log,"dx_crop",load(&dx_crop));
    z72_diagnostics_u32(log,"src_w",source_size&0xffffu);
    z72_diagnostics_u32(log,"src_h",source_size>>16);
    z72_diagnostics_u32(log,"task",layout->task);
    z72_diagnostics_u32(log,"raw_4d4",load(&raw_4d4));
    z72_diagnostics_u32(log,"raw_4d6",load(&raw_4d6));
    z72_diagnostics_u32(log,"raw_2795",load(&raw_2795));
    z72_diagnostics_u32(log,"fail_stop",fail_snap.stop);
    z72_diagnostics_u32(log,"fail_sub",fail_snap.sub);
    z72_diagnostics_u32(log,"fail_y",fail_snap.y);
    z72_diagnostics_u32(log,"fail_pend_y",fail_snap.pend_y);
    z72_diagnostics_u32(log,"dup_slot_skips",load(&dup_slot_skips));
    z72_diagnostics_u32(log,"cadence",load(&last_cadence));
    z72_diagnostics_u32(log,"evf_lock",load(&evf_lock_ready));
    z72_diagnostics_u32(log,"fail_cadence",fail_snap.cadence);
    z72_diagnostics_u32(log,"fail_stage",fail_snap.stage);
    z72_diagnostics_u32(log,"fail_seen",fail_snap.seen);
    z72_diagnostics_u32(log,"fail_task",fail_snap.task);
    z72_diagnostics_u32(log,"fail_rate",fail_snap.rate);
    z72_diagnostics_u32(log,"fail_dx",fail_snap.dx);
    z72_diagnostics_u32(log,"fail_4d4",fail_snap.r4d4);
    z72_diagnostics_u32(log,"fail_2795",fail_snap.r2795);
    z72_diagnostics_u32(log,"fail_src_w",fail_snap.src_w);
    z72_diagnostics_u32(log,"fail_src_h",fail_snap.src_h);
    z72_diagnostics_u32(log,"session",load(&session));
    z72_diagnostics_u32(log,"stop",load(&stop_reason));
    z72_diagnostics_u32(log,"frames",load(&consumed));
    z72_diagnostics_u32(log,"io_error",clip.io_error);
}

static const struct z72_diagnostics_source diagnostics={"movie_log3g10",collect};

__attribute__((visibility("hidden"))) const struct z72_feature z72_movie_log3g10={
    .prepare_hooks=ft_prepare_hooks,.install_hooks=ft_install_hooks,
    .load_settings=load_choice,.after_live_idle=try_deferred_enable,
    .observe_raw_input=input,.owns_movie_capture=enabled,
    .movie_status_icon=icon,.resources=&resources,.diagnostics=&diagnostics,
};
