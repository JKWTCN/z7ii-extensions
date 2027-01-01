/* SPDX-License-Identifier: MIT */
#include "airdrop_tcp.h"
#include "lwip/priv/tcp_priv.h"
#include <string.h>

/* One full advertised receive window. Only grant new credit when BearSSL
 * actually reads the bytes. An orderly FIN can follow the last response
 * before the TLS reader gets scheduled. */
static struct {
    struct awdl_tcp_port port;
    const struct airdrop_tcp_driver *driver;
    struct tcp_pcb *pcb;
    u32 head,used;
    u32 written;                        /* Position after the last byte for lwIP. */
    u32 acked,quiet,probes,smooth,step; /* See pace. */
    int connected,fin;
    unsigned char data[TCP_WND];
} stream;

static void failed(void *arg,err_t code)
{
    (void)arg;
    (void)code;
    stream.pcb=0; /* Already released by lwIP. */
}

static err_t connected(void *arg,struct tcp_pcb *pcb,err_t code)
{
    (void)arg;
    if (code!=ERR_OK || pcb!=stream.pcb || !ip_addr_cmp(&pcb->remote_ip,&stream.port.peer))
        return ERR_VAL;
    stream.connected=1;
    return ERR_OK;
}

static err_t received(void *arg,struct tcp_pcb *pcb,struct pbuf *p,err_t code)
{
    (void)arg;
    if (pcb!=stream.pcb || code!=ERR_OK) return ERR_VAL;
    if (!p) {
        stream.fin=1;
        return ERR_OK;
    }
    const u32 n=p->tot_len;
    if (n>TCP_WND-stream.used) return ERR_MEM;
    u32 tail=stream.head+stream.used;
    if (tail>=TCP_WND) tail-=TCP_WND;
    const u32 first=n<TCP_WND-tail ? n : TCP_WND-tail;
    if (pbuf_copy_partial(p,stream.data+tail,first,0)!=first ||
        (n>first && pbuf_copy_partial(p,stream.data,n-first,first)!=n-first)) return ERR_MEM;
    stream.used+=n;
    pbuf_free(p);
    return ERR_OK;
}

static int link_active(void)
{
    const struct airdrop_tcp_driver *d=stream.driver;
    return d && d->active() &&
        awdl_has_neighbor(d->session,(const unsigned char *)ip_2_ip6(&stream.port.peer)->addr,d->micros());
}

static int active(void) { return stream.pcb && link_active(); }

static int io_failed(void)
{
    stream.connected=0;
    return -1;
}

/* A receiver visits this channel for a few slots in a row. It comes back
 * several milliseconds later than it announced, and whatever was sent until
 * then is lost. So begin each visit with two segments, which every receiver
 * acknowledges at once, and repeat them until it does. Then fill the window.
 * The same question finds out what else got lost. lwIP's own timers are too
 * slow for visits of a quarter of a second.
 * If nothing gets through for longer than a receiver is ever late, try a
 * more robust rate, but not for every one of the repeats of a long visit. */
enum { WINDOW=64, PROBE=2, REPEAT_MS=8, SILENCE=5, SILENCES=32, SMOOTH_BYTES=512*1024 };
static void pace(void)
{
    const struct airdrop_tcp_driver *d=stream.driver;
    struct tcp_pcb *pcb=stream.pcb;
    const u32 now=d->ms();
    if (pcb->lastack!=stream.acked) {
        stream.smooth+=pcb->lastack-stream.acked;
        stream.acked=pcb->lastack;
        stream.quiet=now;
        stream.probes=0;
        if (stream.step && stream.smooth>=SMOOTH_BYTES) {
            stream.smooth=0;
            d->rate(--stream.step);
        }
    }
    if (!awdl_window(d->session,stream.port.neighbor,d->micros())) {
        stream.probes=1;
        stream.quiet=now-REPEAT_MS;
    } else if (!pcb->unacked || d->sending()) stream.quiet=now;
    else if (now-stream.quiet>=REPEAT_MS) {
        stream.quiet=now;
        if (++stream.probes%SILENCES==SILENCE && stream.step<AWDL_RATES-1) {
            stream.smooth=0;
            d->rate(++stream.step);
        }
        pcb->cwnd=PROBE*pcb->mss;
        awdl_tcp_reorder(pcb);
        tcp_rexmit_rto(pcb);
        pcb->nrtx=0;
    }
    pcb->cwnd=(stream.probes ? PROBE : WINDOW)*pcb->mss;
}

void airdrop_tcp_service(void)
{
    if (stream.pcb) pace();
    awdl_tcp_push(&stream.port);
}

static int advance(u32 start,u32 calls,u32 limit)
{
    const struct airdrop_tcp_driver *d=stream.driver;
    return active() && calls<limit && d->ms()-start<limit && d->poll(&stream.port) && active();
}

/* Allow one 16-slot channel cycle plus margin. Bound the poll count
 * independently, even if the clock stalls. */
enum { CLOSE_MS=1100 };
static int closing(u32 polls,u32 start)
{
    return polls<CLOSE_MS && stream.driver->ms()-start<CLOSE_MS && link_active();
}

/* Never reuse the closed PCB. */
static void finish_close(void)
{
    const struct airdrop_tcp_driver *d=stream.driver;
    const u32 start=d->ms();
    for (u32 i=0;closing(i,start);++i)
        if (!awdl_tcp_push(&stream.port) || !d->poll(&stream.port)) break;
}

/* A receiver that hears nothing more waits for the rest for minutes. It only
 * accepts a reset with the number of the byte that it expects next. That is
 * the first one without an ACK. If an ACK got lost it is a later one, and the
 * receiver answers the second reset with the right number. lwIP then resets
 * that. Nobody confirms a reset, so repeat them during one visit. */
static void reset(struct tcp_pcb *pcb)
{
    enum { TIMES=6, PAUSE_MS=15 };
    const struct airdrop_tcp_driver *d=stream.driver;
    const u32 numbers[2]={pcb->lastack,pcb->snd_nxt},expected=pcb->rcv_nxt;
    const u16_t local=pcb->local_port,remote=pcb->remote_port;
    const int open=pcb->state>=ESTABLISHED;
    tcp_abandon(pcb,0);
    const u32 start=d->ms();
    u32 told=0,last=start-PAUSE_MS;
    for (u32 i=0;open && closing(i,start);++i) {
        if (d->ms()-last>=PAUSE_MS && !d->sending()) {
            if (told==TIMES) break;
            const u32 before=stream.port.sent;
            for (u32 j=0;j<2;++j)
                tcp_rst_netif(&stream.port.netif,numbers[j],expected,&stream.port.local,&stream.port.peer,local,remote);
            if (stream.port.sent!=before) { ++told; last=d->ms(); }
        }
        if (!d->poll(&stream.port)) break;
    }
}

void airdrop_tcp_disconnect(int stopped)
{
    if (stream.pcb) {
        struct tcp_pcb *pcb=stream.pcb;
        tcp_recv(pcb,0);
        tcp_err(pcb,0);
        stream.pcb=0;
        /* Only close gracefully after the peer acknowledged every write
         * and the reader consumed the response. lwIP must not keep lent data.
         * FIN carries the latest ACK, including a peer's earlier FIN. */
        if (!stopped && stream.connected && !stream.used && !pcb->refused_data &&
            pcb->rcv_wnd==TCP_WND && pcb->snd_buf==TCP_SND_BUF &&
            link_active() && tcp_close(pcb)==ERR_OK) finish_close();
        else reset(pcb);
    }
    awdl_tcp_detach(&stream.port);
    stream.pcb=0;
    stream.driver=0;
    stream.head=stream.used=stream.written=0;
    stream.acked=stream.quiet=stream.probes=stream.smooth=stream.step=0;
    stream.connected=stream.fin=0;
    memset(stream.data,0,sizeof(stream.data));
}

int airdrop_tcp_connect(const struct airdrop_tcp_driver *d,const struct airdrop_mdns_peer *peer)
{
    if (stream.driver || !d || !d->ms || !d->micros || !d->session || !d->poll || !d->active ||
        !d->sending || !d->rate || !d->active() || !peer || !peer->port || peer->port>65535u ||
        !awdl_has_neighbor(d->session,peer->address,d->micros()) ||
        !awdl_tcp_attach(&stream.port,d->session,peer->address,d->send)) return 0;
    stream.driver=d;
    struct tcp_pcb *pcb=stream.pcb=tcp_new_ip_type(IPADDR_TYPE_V6);
    if (!pcb) goto fail;
    tcp_bind_netif(pcb,&stream.port.netif);
    tcp_err(pcb,failed);
    tcp_recv(pcb,received);
    tcp_nagle_disable(pcb);
    if (tcp_bind(pcb,&stream.port.local,0)!=ERR_OK ||
        tcp_connect(pcb,&stream.port.peer,(u16_t)peer->port,connected)!=ERR_OK) goto fail;
    stream.acked=pcb->lastack;
    d->rate(0);
    const u32 start=d->ms();
    for (u32 i=0;!stream.connected;++i)
        if (!advance(start,i,8000)) goto fail;
    return 1;
fail:
    stream.connected=0;
    airdrop_tcp_disconnect(1);
    return 0;
}

int airdrop_tcp_read(void *ctx,unsigned char *data,size_t bytes)
{
    (void)ctx;
    if (!stream.connected || !data || !bytes || !active()) return io_failed();
    const u32 start=stream.driver->ms();
    for (u32 i=0;!stream.used;++i)
        if (stream.fin || !advance(start,i,60000)) return io_failed();
    u32 n=stream.used;
    if (n>bytes) n=(u32)bytes;
    if (n>TCP_WND-stream.head) n=TCP_WND-stream.head;
    memcpy(data,stream.data+stream.head,n);
    stream.head+=n;
    if (stream.head==TCP_WND) stream.head=0;
    stream.used-=n;
    tcp_recved(stream.pcb,(u16_t)n);
    return (int)n;
}

/* Hand lwIP as much as fits below the limit of unacknowledged bytes. */
static int put(const unsigned char *data,u32 bytes,u32 limit,u8_t flags)
{
    if (!stream.connected || !data || !bytes || !active()) return io_failed();
    const u32 start=stream.driver->ms();
    for (u32 i=0;!stream.fin;++i) {
        const u32 held=TCP_SND_BUF-stream.pcb->snd_buf;
        u32 n=held<limit ? limit-held : 0;
        if (n>bytes) n=bytes;
        if (n>0xffffu) n=0xffffu;
        if (n) {
            const err_t accepted=tcp_write(stream.pcb,data,(u16_t)n,flags);
            if (accepted==ERR_OK) {
                stream.written+=n;
                tcp_output(stream.pcb);
                return (int)n;
            }
            if (accepted!=ERR_MEM) break;
        }
        if (!advance(start,i,30000)) break;
    }
    return io_failed();
}

int airdrop_tcp_write(void *ctx,const unsigned char *data,size_t bytes)
{
    /* The copies have to fit lwIP's heap. Short writes are normal. */
    enum { COPIED=48*TCP_MSS };
    (void)ctx;
    return put(data,(u32)bytes,COPIED,TCP_WRITE_FLAG_COPY);
}

int airdrop_tcp_lend(const unsigned char *data,u32 bytes,u32 *end)
{
    while (bytes) {
        const int n=put(data,bytes,TCP_SND_BUF,0);
        if (n<0) return 0;
        data+=n;
        bytes-=(u32)n;
    }
    *end=stream.written;
    return 1;
}

int airdrop_tcp_acknowledged(u32 *position)
{
    if (!stream.connected || !active() || !stream.driver->poll(&stream.port) || !active()) {
        io_failed();
        return 0;
    }
    *position=stream.written-(TCP_SND_BUF-stream.pcb->snd_buf);
    return 1;
}
