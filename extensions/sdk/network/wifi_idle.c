/* SPDX-License-Identifier: MIT */
#include "wireless.h"
#include "features.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum {
    LS_WIFI=0xb297b048u, AP_HANDLER=LS_WIFI+0x38u, CONNECTED_HANDLER=LS_WIFI+0x44u,
    AP_NATIVE=0x1045680du, CONNECTED_NATIVE=0x1045659fu,
    IDLE_EVENT=0x8000u, SHUTDOWN_EVENTS=0x242u,
    PC_WIFI=0xb298e980u, PC_IDLE_HANDLER=PC_WIFI+8u, PC_IDLE_NATIVE=0x1045d081u,
    PC_CONNECTION_STATE=0xb29a1e8fu,
    PC_INIT_NATIVE=0x10476fcdu, PC_INIT_SLOT_0=0xb2bf7b30u, PC_INIT_SLOT_1=0xb2bf7b44u
};

static int holds_wifi(void)
{
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (feature->holds_wifi && feature->holds_wifi()) return 1;
    }
    return 0;
}

static u32 postpone_ap_idle(u32 context,u32 events)
{
    if (context!=LS_WIFI || !(events&IDLE_EVENT) || (events&SHUTDOWN_EVENTS) ||
        *(const volatile unsigned char *)(context+0x75)!=2 || !holds_wifi()) return events;
    CALL(0x103bf215u,void,u32,u32)(context+0x54,WORD(context+0x60));
    return events&~IDLE_EVENT;
}

static void ap_event(u32 context,u32 events)
{
    z72_wireless_notify_network();
    events=postpone_ap_idle(context,events);
    if (events) CALL(AP_NATIVE,void,u32,u32)(context,events);
}

static void connected_event(u32 context,u32 events)
{
    z72_wireless_notify_network();
    events=postpone_ap_idle(context,events);
    if (events) CALL(CONNECTED_NATIVE,void,u32,u32)(context,events);
}

static void pc_idle(void)
{
    z72_wireless_notify_network();
    u32 delay=WORD(PC_WIFI+0x4c);
    if (*(const volatile unsigned char *)PC_CONNECTION_STATE==2 && delay==300000u && holds_wifi())
        CALL(0x10476a93u,void,u32)(delay);
    else CALL(PC_IDLE_NATIVE,void,void)();
}

static u32 pc_init_wake(void)
{
    z72_wireless_notify_network();
    return CALL(PC_INIT_NATIVE,u32,void)();
}

void z72_wifi_idle_install(void)
{
    u32 i=0;
    while (i<Z72_FEATURE_COUNT && !z72_feature_registry[i]->holds_wifi) ++i;
    if (i==Z72_FEATURE_COUNT) return;
    u32 native=AP_NATIVE;
    int ap_ok=__atomic_compare_exchange_n((u32 *)AP_HANDLER,&native,(u32)ap_event,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    native=CONNECTED_NATIVE;
    int conn_ok=__atomic_compare_exchange_n((u32 *)CONNECTED_HANDLER,&native,(u32)connected_event,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    native=PC_IDLE_NATIVE;
    __atomic_compare_exchange_n((u32 *)PC_IDLE_HANDLER,&native,(u32)pc_idle,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    int pc_init_ok=z72_wireless_pc_init_hooked();
    if (!pc_init_ok && WORD(PC_INIT_SLOT_0)==PC_INIT_NATIVE && WORD(PC_INIT_SLOT_1)==PC_INIT_NATIVE) {
        __atomic_store_n(&WORD(PC_INIT_SLOT_0),(u32)pc_init_wake,__ATOMIC_RELEASE);
        __atomic_store_n(&WORD(PC_INIT_SLOT_1),(u32)pc_init_wake,__ATOMIC_RELEASE);
        z72_wireless_mark_pc_init_hooked();
        pc_init_ok=1;
    }
    if (ap_ok && conn_ok && pc_init_ok) z72_wireless_mark_wakeup_armed();
}
