/* SPDX-License-Identifier: MIT */
#include "awdl_tcp.h"
#include "lwip/init.h"
#include "lwip/ip6.h"
#include "lwip/priv/tcp_priv.h"
#include <string.h>

#if !LWIP_IPV6_SCOPES || LWIP_IPV4 || !NO_SYS || LWIP_TIMERS
#error "Use the scoped IPv6 single-worker lwIP configuration"
#endif

static u32 clock_ms,last_timer,initialized;
u32_t sys_now(void) { return clock_ms; }

static u32 (*random_source)(void);
void awdl_tcp_entropy(u32 (*random_word)(void)) { random_source=random_word; }

unsigned int awdl_tcp_random(void)
{
    if (random_source) return random_source();
#if __STDC_HOSTED__
    /* Deterministic, for the offline tests only. */
    static u32 fixture;
    return ++fixture;
#else
    return 0;
#endif
}

void awdl_tcp_start(u32 now_ms)
{
    clock_ms=last_timer=now_ms;
    if (!initialized) {
        lwip_init();
        initialized=1;
    }
}

static u32 sequence(const struct tcp_seg *segment) { return lwip_ntohl(segment->tcphdr->seqno); }

void awdl_tcp_reorder(struct tcp_pcb *pcb)
{
    struct tcp_seg *const first=pcb->unsent;
    if (!first || !pcb->unacked || !TCP_SEQ_LT(sequence(first),sequence(pcb->unacked))) return;
    pcb->unsent=first->next;
    first->next=pcb->unacked;
    pcb->unacked=first;
}

void awdl_tcp_tick(u32 now_ms)
{
    clock_ms=now_ms;
    /* Catch up after a delayed wake, with a hard limit on work per poll. */
    for (u32 i=0;i<4 && now_ms-last_timer>=TCP_TMR_INTERVAL;++i) {
        last_timer+=TCP_TMR_INTERVAL;
        for (struct tcp_pcb *pcb=tcp_active_pcbs;pcb;pcb=pcb->next) awdl_tcp_reorder(pcb);
        tcp_tmr();
    }
}

static const void *address(const ip_addr_t *ip) { return ip_2_ip6(ip)->addr; }

static int matches(const struct awdl_tcp_port *p)
{
    return p && p->session && p->neighbor->valid &&
        !memcmp(p->session->ip,address(&p->local),16) &&
        !memcmp(p->neighbor->ip,address(&p->peer),16);
}

/* Private TCP-only link. No extension headers, routing, multicast, neighbor
 * discovery or forwarding. lwIP verifies the TCP pseudo-header checksum. */
static int segment(const unsigned char *ip,u32 n,const ip_addr_t *from,const ip_addr_t *to)
{
    if (!ip || n<60 || n>AWDL_IPV6_MTU || ip[0]>>4!=6 || ip[6]!=6 || !ip[7] ||
        (((u32)ip[4]<<8)|ip[5])!=n-40u || memcmp(ip+8,address(from),16) ||
        memcmp(ip+24,address(to),16)) return 0;
    const u32 header=(ip[52]>>4)*4u;
    return header>=20 && header<=n-40;
}

static err_t output(struct netif *net,struct pbuf *packet,const ip6_addr_t *dst)
{
    struct awdl_tcp_port *p=net->state;
    if (!matches(p) || !ip6_addr_cmp(dst,ip_2_ip6(&p->peer))) return ERR_RTE;
    if (!p->send(p,packet)) return ERR_MEM;
    ++p->sent;
    return ERR_OK;
}

static err_t setup(struct netif *net)
{
    net->name[0]='a';
    net->name[1]='w';
    net->mtu=AWDL_IPV6_MTU;
    net->output_ip6=output;
    return ERR_OK;
}

static void scoped(ip_addr_t *out,const unsigned char ip[16],struct netif *net)
{
    memcpy(ip_2_ip6(out)->addr,ip,16);
    ip6_addr_assign_zone(ip_2_ip6(out),IP6_UNICAST,net);
}

int awdl_tcp_attach(struct awdl_tcp_port *p,struct awdl_session *s,const unsigned char peer[16],awdl_tcp_send send)
{
    if (!initialized || !p || p->session || !s || !s->channel || !peer || !send ||
        !memcmp(s->ip,peer,16)) return 0;
    struct awdl_neighbor *neighbor=0;
    for (u32 i=0;i<AWDL_NEIGHBORS;++i)
        if (s->peers[i].valid && !memcmp(s->peers[i].ip,peer,16)) {
            neighbor=s->peers+i;
            break;
        }
    if (!neighbor || !netif_add_noaddr(&p->netif,p,setup,ip6_input)) return 0;
    p->session=s;
    p->neighbor=neighbor;
    p->send=send;
    scoped(&p->local,s->ip,&p->netif);
    scoped(&p->peer,peer,&p->netif);
    netif_ip6_addr_set(&p->netif,0,ip_2_ip6(&p->local));
    netif_ip6_addr_set_state(&p->netif,0,IP6_ADDR_PREFERRED);
    netif_set_link_up(&p->netif);
    netif_set_up(&p->netif);
    return 1;
}

int awdl_tcp_push(const struct awdl_tcp_port *p)
{
    if (!p || !p->session) return 0;
    const u8_t index=netif_get_index(&p->netif);
    int active=0;
    for (struct tcp_pcb *pcb=tcp_active_pcbs;pcb;pcb=pcb->next) {
        if (pcb->netif_idx!=index) continue;
        tcp_output(pcb);
        active=1;
    }
    /* The peer's FIN ends the connection before its ACK has left. */
    for (struct tcp_pcb *pcb=tcp_tw_pcbs;pcb;pcb=pcb->next) {
        if (pcb->netif_idx!=index || !(pcb->flags&TF_ACK_NOW)) continue;
        tcp_output(pcb);
        active=1;
    }
    return active;
}

void awdl_tcp_detach(struct awdl_tcp_port *p)
{
    if (!p || !p->session) return;
    /* A cancelled handshake can leave a SYN_RCVD child which has not yet
     * reached the listener's accept callback. Retire only our own zone. */
    const u8_t index=netif_get_index(&p->netif);
    for (struct tcp_pcb *pcb=tcp_active_pcbs,*next;pcb;pcb=next) {
        next=pcb->next;
        if (pcb->netif_idx==index) {
            tcp_err(pcb,0);
            tcp_abandon(pcb,0);
        }
    }
    for (struct tcp_pcb *pcb=tcp_tw_pcbs,*next;pcb;pcb=next) {
        next=pcb->next;
        if (pcb->netif_idx==index) tcp_abandon(pcb,0);
    }
    netif_remove(&p->netif);
    memset(p,0,sizeof(*p));
}

int awdl_tcp_in(void *ctx,const unsigned char *ip,u32 bytes)
{
    struct awdl_tcp_port *p=ctx;
    if (!matches(p) || !segment(ip,bytes,&p->peer,&p->local)) return 0;
    struct pbuf *packet=pbuf_alloc(PBUF_RAW,bytes,PBUF_RAM);
    if (!packet) return 0;
    if (pbuf_take(packet,ip,bytes)==ERR_OK &&
        p->netif.input(packet,&p->netif)==ERR_OK) return 1;
    pbuf_free(packet);
    return 0;
}
