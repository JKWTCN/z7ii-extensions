/* SPDX-License-Identifier: MIT */
#include "wireless_aux.h"

#define WORD(a) (*(volatile u32 *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define AP_STATE WORD(0xb12007f0u)
#define STA_CONTEXT WORD(0xb1200820u)

volatile u32 wifi_aux_services_enabled;
_Alignas(8) static unsigned char aux_watch_stack[2048];
static int aux_watch_started;
static volatile u32 aux_watch_delay=500u;

static int ap_active(void)
{
    u32 state=AP_STATE;
    return state==2 || state==3;
}

u32 z72_aux_network_mode(void)
{
    u32 state=AP_STATE;
    if (!state) return 0;
    return ap_active() ? 1u : (state==6 || STA_CONTEXT) ? 2u : 0u;
}

static void aux_watch_task(u32 argument)
{
    (void)argument;
    for (;;) {
        u32 mode=z72_aux_network_mode();
        if (mode) {
            u32 enabled=wifi_aux_services_enabled;
            if (enabled) {
                for (const struct z72_aux_network_client *const *client=z72_aux_clients;*client;++client)
                    if (enabled&(1u<<(client-z72_aux_clients))) (*client)->changed(mode,mode,1);
            }
            aux_watch_delay=500u;
            CALL(0xb10a5f68u,u32,u32)(500u);
        } else {
            u32 wait=aux_watch_delay;
            if (wait<500u) wait=500u;
            CALL(0xb10a5f68u,u32,u32)(wait);
            if (wait<4000u) {
                wait<<=1;
                if (wait>4000u) wait=4000u;
                aux_watch_delay=wait;
            }
        }
    }
}

static void aux_watch_start(void)
{
    if (aux_watch_started) return;
    struct {
        unsigned short attributes,pad0;
        u32 argument,entry;
        unsigned short priority,pad1;
        u32 stack_bytes,stack;
    } task={2,0,0,(u32)aux_watch_task,10,0,sizeof(aux_watch_stack),(u32)aux_watch_stack};
    if (CALL(0xb10a6d40u,int,const void *)(&task)>0) aux_watch_started=1;
}

static void notify(u32 previous,int start)
{
    u32 enabled=wifi_aux_services_enabled;
    if (!enabled) return;
    u32 mode=z72_aux_network_mode();
    int active_start=start && mode!=0;
    for (const struct z72_aux_network_client *const *client=z72_aux_clients;*client;++client)
        if (enabled&(1u<<(client-z72_aux_clients))) (*client)->changed(previous,mode,active_start);
    if (active_start) {
        aux_watch_delay=500u;
        aux_watch_start();
    }
}

u32 wifi_aux_ap(u32 event,volatile u32 *request)
{
    int start=request[0]!=0xffffffffu;
    u32 result=z72_wifi_aux_ap(event,request);
    notify(0,start && ap_active());
    return result;
}

u32 wifi_aux_sta(u32 event,volatile u32 *request)
{
    u32 context=request[1];
    int start=request[0]!=0xffffffffu && context && !STA_CONTEXT;
    u32 result=z72_wifi_aux_sta(event,request);
    notify(0,start && STA_CONTEXT==context);
    return result;
}

u32 wifi_aux_init(u32 event,volatile u32 *request)
{
    int start=request[0]!=0xffffffffu;
    u32 result=CALL(0xb107149du,u32,u32,volatile u32 *)(event,request);
    notify(0,start);
    return result;
}

u32 wifi_aux_radio_stop(u32 event,volatile u32 *request)
{
    u32 previous=z72_aux_network_mode();
    u32 result=CALL(0xb10715fbu,u32,u32,volatile u32 *)(event,request);
    notify(previous,0);
    return result;
}

u32 wifi_aux_ap_stop(u32 event,volatile u32 *request)
{
    u32 previous=z72_aux_network_mode();
    u32 result=CALL(0xb1071a7du,u32,u32,volatile u32 *)(event,request);
    notify(previous,0);
    return result;
}

u32 z72_main(const void *api)
{
    (void)api;
    return 0;
}
