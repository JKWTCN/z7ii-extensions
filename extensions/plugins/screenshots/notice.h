/* SPDX-License-Identifier: MIT */
/* Native non-modal message panel; all GUI calls stay on the native GUI task.
 * See portrait_display/draw.c for the notification widget identity/layout. */
enum { NOTICE_SAVED=1, NOTICE_FAILED, NOTICE_PARTIAL, NOTICE_MS=1500 };
static u32 notice_pending,notice_posted,notice_active,notice_started,notice_label,notice_hidden;
static u32 notice_first,notice_cancel,notice_calls,notice_queued_calls,notice_retry,notice_tries,notice_reason,notice_kind,notice_reposts,notice_defer;
static struct attempt notice_record;
static int notice_owned(void);
static const unsigned short *notice_text(u32 language,u32 offset)
{
    static const unsigned short *const texts[3][3]={
        {u"Screenshot saved",u"Screenshot failed",u"BMP saved; JPEG failed"},
        {u"截图已保存",u"截图失败",u"BMP 已保存，JPEG 失败"},
        {u"截圖已儲存",u"截圖失敗",u"BMP 已儲存，JPEG 失敗"}
    };
    return texts[language<3 ? language : 0][offset];
}
static void notice_bind(u32 first,u32 icon) { (void)icon;notice_first=first; }
static const struct z72_menu_resources notice_resources={.labels=3,.label=notice_text,.bind=notice_bind};
static void notice_log(u32 result,u32 state,u32 reason)
{
    struct attempt a=notice_record;
    a.source=3;a.popup=state;a.plabel=notice_label;a.pdetail=reason;
    attempt_push(a,result); /* Metadata only, even on the GUI/input tasks. */
}
static void notice_queue(u32 kind,u32 id)
{
    notice_record=current_attempt;notice_record.id=id;notice_kind=kind;notice_reposts=notice_defer=0;
    notice_posted=now();notice_queued_calls=notice_calls;notice_retry=notice_tries=notice_reason=0;
    __atomic_store_n(&notice_pending,kind,__ATOMIC_RELEASE);
}
static int notice_blocked(void)
{
    /* A fresh Fn1 supersedes feedback that has not appeared. Native GUI calls
     * that dismiss a panel stay on the GUI task, never the physical producer. */
    if (__atomic_exchange_n(&notice_pending,0,__ATOMIC_ACQ_REL)) notice_log(ATT_POPUP_CANCEL,0,1);
    u32 active=__atomic_load_n(&notice_active,__ATOMIC_ACQUIRE);
    if (active && !notice_owned()) {
        notice_log(ATT_POPUP_LOST,0,0);
        __atomic_store_n(&notice_active,0,__ATOMIC_RELEASE);notice_hidden=0;active=0;
    }
    if (ui_screen_active()) {
        /* Selected menu/playback GUI and notification are separate planes.
         * Copy that GUI now and ask its owner to retire any old feedback. */
        if (active) __atomic_store_n(&notice_cancel,1,__ATOMIC_RELEASE);
        notice_hidden=0;return 0;
    }
    return active || (notice_hidden && (u32)(now()-notice_hidden)<200);
}
static int notice_owned(void)
{
    /* The native panel frees its temporary widgets/pool before returning.
     * Its current notification ID is the persistent ownership token. Factory
     * IDs end below our feature text IDs; consumers compare/bounded-search it. */
    return CALL(0x10712c25u,u32,void)() && CALL(0x1071259fu,u32,void)()==notice_label;
}
static void notice_watchdog(void)
{
    if (__atomic_load_n(&notice_pending,__ATOMIC_ACQUIRE) && (u32)(now()-notice_posted)>=5000) {
        if (__atomic_exchange_n(&notice_pending,0,__ATOMIC_ACQ_REL))
            notice_log(ATT_POPUP_EXPIRED,0,notice_reason | (notice_calls==notice_queued_calls ? 128 : 64));
    }
}
static void notice_update(void)
{
    if (!armed) return;
    ++notice_calls;notice_watchdog();
    u32 time=now();
    if (__atomic_exchange_n(&notice_cancel,0,__ATOMIC_ACQ_REL)) {
        if (notice_owned()) CALL(0x107125a5u,void,void)();
        u32 visible=notice_owned();notice_log(ATT_POPUP_CANCEL,visible,2);
        if (visible) { notice_started=time;__atomic_store_n(&notice_active,1,__ATOMIC_RELEASE);return; }
        notice_hidden=time ? time : 0xffffffffu;
        __atomic_store_n(&notice_active,0,__ATOMIC_RELEASE);return;
    }
    if (__atomic_load_n(&notice_active,__ATOMIC_ACQUIRE)) {
        if (!notice_owned()) {
            notice_log(ATT_POPUP_LOST,0,0);
            notice_hidden=time ? time : 0xffffffffu;__atomic_store_n(&notice_active,0,__ATOMIC_RELEASE);
            /* A menu-close redraw can dismiss our panel almost immediately.
             * Repost once after settling, only if there is no foreign panel.
             * A fresh Fn1 still supersedes this pending feedback. */
            if ((u32)(time-notice_started)<NOTICE_MS && !notice_reposts &&
                !CALL(0x10712c25u,u32,void)()) {
                ++notice_reposts;notice_posted=notice_retry=time;notice_queued_calls=notice_calls;
                notice_defer=1;notice_tries=0;
                __atomic_store_n(&notice_pending,notice_kind,__ATOMIC_RELEASE);
            }
        }
        else if ((u32)(time-notice_started)>=NOTICE_MS) {
            CALL(0x107125a5u,void,void)(); /* Never dismiss a replaced Nikon notice. */
            u32 visible=notice_owned();notice_log(ATT_POPUP_HIDE,visible,0);
            if (visible) { notice_started=time;return; }
            notice_hidden=time ? time : 0xffffffffu;
            __atomic_store_n(&notice_active,0,__ATOMIC_RELEASE);
        }
        return;
    }
    u32 pending=__atomic_load_n(&notice_pending,__ATOMIC_ACQUIRE);
    if (!pending) return;
    if ((notice_defer && (u32)(time-notice_retry)<250) ||
        (notice_tries && (u32)(time-notice_retry)<500)) return;
    notice_defer=0;
    notice_reason=(!notice_first ? 1u : 0u) |
        (__atomic_load_n(&job,__ATOMIC_ACQUIRE)!=IDLE ? 2u : 0u) |
        (!capture_idle() ? 4u : 0u) | (ui_screen_active() ? 8u : 0u) |
        (CALL(0x10712c25u,u32,void)() ? 16u : 0u) | (CALL(0x106355a1u,u32,void)() ? 32u : 0u);
    if (notice_reason) return;
    notice_label=notice_first+pending-1;notice_started=time;
    /* Exact icon-free stock descriptor 1, as copied by 10711fb0.
     * These are palette IDs/style flags, not direct RGBA values. Keep the
     * native text bank/attribute path used by ordinary notification widgets. */
    static u32 panel[8];
    for (u32 i=0;i<8;++i) panel[i]=WORD(0x1094104cu+4*i);
    panel[0]=notice_label;
    /* Exact label-ID/no-abort protocol of stock 10711fde. pixel_merge's
     * visible status labels likewise use kind 1; kind 2 is a dynamic text
     * SLOT, not a label ID. Never index that slot bank with a feature label.
     * No abort between the backing rectangle and its label. */
    CALL(0x10711badu,void,u32,u32,const void *,u32,u32)(1,notice_label,panel,1,0);
    if (notice_owned()) {
        __atomic_store_n(&notice_active,1,__ATOMIC_RELEASE);
        __atomic_store_n(&notice_pending,0,__ATOMIC_RELEASE);notice_log(ATT_POPUP_SHOW,1,notice_reposts);
    } else {
        notice_retry=time;++notice_tries;notice_log(ATT_POPUP_REFUSED,0,notice_tries);
        if (notice_tries>=2) __atomic_store_n(&notice_pending,0,__ATOMIC_RELEASE);
    }
}
