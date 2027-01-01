/* SPDX-License-Identifier: MIT */
#include "awdl_link.h"
#include "airdrop_tcp.h"
#include <string.h>

/* Single sender task. Keep packet buffers off its 16 KiB stack. No AP,
 * station, OS routing or filesystem callbacks are available here. */
enum { RX_BUDGET=16, INBOX=AWDL_NEIGHBORS, BROWSE_MS=8000, DISCOVER_MS=6000, FAREWELL_MS=6000, CLOCK_MARGIN=1000 };
static struct {
    const struct awdl_backend *radio;
    struct awdl_session session;
    struct awdl_tcp_port *tcp;
    struct {
        u32 generation,received;
        struct airdrop_mdns_peer peer;
    } inbox[INBOX];
    u32 head,count,mac_seq,start_ms,last_rx,discover_ms,leave_ms,failed;
    int attempted,running,browsing,leaving;
} radio_link;

static u32 millis(void) { return radio_link.radio->ms(); }
static u32 micros(void) { return radio_link.radio->micros(); }
static u32 error(void) { return radio_link.failed; }
static int collecting(void)
{
    return radio_link.browsing && millis()-radio_link.start_ms<BROWSE_MS;
}
static int active(void)
{
    const struct awdl_backend *r=radio_link.radio;
    if (!radio_link.running || radio_link.failed) return 0;
    return radio_link.leaving ? r->owned() && millis()-radio_link.leave_ms<FAREWELL_MS : r->active();
}
/* From here on the job may have been stopped. The receiver must still get to
 * know that. */
static void leave(void)
{
    radio_link.leaving=1;
    radio_link.leave_ms=millis();
}

/* Nothing is sent after a failed entropy read. */
static u32 random_word(void)
{
    u32 value=0;
    if (!radio_link.radio->entropy((unsigned char *)&value,sizeof(value)))
        radio_link.failed=MTA_SEND_ENTROPY_FAILED;
    return value;
}

static int start(const unsigned char *wake,u32 bytes)
{
    const struct awdl_backend *r=radio_link.radio;
    unsigned char expected[AIRDROP_WAKE_BYTES];
    if (!r || radio_link.attempted || !r->active() || !wake || bytes!=sizeof(expected) ||
        airdrop_ble_wake(expected,sizeof(expected),wake+10)!=bytes || memcmp(wake,expected,bytes)) return 0;
    radio_link.attempted=1;
    if (!r->start(wake,bytes)) { radio_link.failed=SEND_ERR_RADIO; return 0; }
    radio_link.start_ms=millis();
    radio_link.last_rx=micros();
    if (!awdl_begin(&radio_link.session,r->address,r->channel,radio_link.last_rx)) return 0;
    radio_link.mac_seq=random_word()&4095;
    if (radio_link.failed) return 0;
    awdl_tcp_entropy(random_word);
    awdl_tcp_start(radio_link.start_ms);
    radio_link.browsing=radio_link.running=1;
    return active();
}

static int deliver(void *context,const unsigned char *ip,u32 bytes)
{
    if (ip[6]==6) return radio_link.tcp && awdl_tcp_in(radio_link.tcp,ip,bytes);
    /* Collect now, in radio order. A later action in this same batch can
     * revoke a partial record, or even a completed endpoint. */
    struct airdrop_mdns_peer peer;
    if (!collecting() || !awdl_service_rx(&radio_link.session,ip,bytes,&peer)) return 0;
    const u32 now=*(const u32 *)context;
    const u32 generation=awdl_generation(&radio_link.session,peer.address,now);
    if (!generation) return 0;
    u32 i=0;
    while (i<radio_link.count &&
           memcmp(radio_link.inbox[(radio_link.head+i)%INBOX].peer.address,peer.address,16)) ++i;
    if (i==INBOX) return 0;
    const u32 tail=(radio_link.head+i)%INBOX;
    radio_link.inbox[tail].received=now;
    radio_link.inbox[tail].generation=generation;
    radio_link.inbox[tail].peer=peer;
    if (i==radio_link.count) ++radio_link.count;
    return 1;
}

/* Never deliver one peer's traffic into another scope. Timestamp before
 * queueing at the radio, never infer a peer's clock from the polling time.
 * Returns 0 only if the radio has failed. A job can be stopped at any moment
 * in here, and its receiver still has to get to know that. */
static int receive(void)
{
    struct awdl_rx_window window={.channel=radio_link.session.channel};
    memcpy(window.local,radio_link.session.address,6);
    for (u32 i=0;i<RX_BUDGET && active();++i) {
        struct awdl_rx rx={0};
        int result=radio_link.radio->receive(&rx);
        if (result!=1) return result==0;
        struct awdl_frame f;
        struct awdl_sync schedule;
        window.now=micros();
        window.last=radio_link.last_rx;
        if (!awdl_rx_accept(&rx,&window,&f,&schedule)) continue;
        radio_link.last_rx=rx.micros;
        if (f.action)
            awdl_action_decoded(&radio_link.session,rx.micros,f.source,&schedule);
        else
            awdl_data_rx(&radio_link.session,rx.micros,f.source,f.body,f.bytes,f.aggregate,deliver,&rx.micros);
    }
    return 1;
}

/* The frame must have left the camera while its receiver still listens. lwIP
 * sends a SYN before anyone can check its random number. */
static unsigned char *reserve(u32 bytes,int unicast,u32 now,u32 room)
{
    if (radio_link.failed || room<=CLOCK_MARGIN) return 0;
    return radio_link.radio->reserve(bytes,unicast,now+room-CLOCK_MARGIN);
}

static int submit(u32 bytes)
{
    const int sent=bytes ? radio_link.radio->send(bytes) : 0;
    if (sent>0) radio_link.mac_seq=(radio_link.mac_seq+1)&4095;
    else if (sent<0 && !radio_link.failed) radio_link.failed=SEND_ERR_RADIO;
    return sent>0;
}

/* A refused announcement or question is not repeated. The next one is due
 * within a slot. */
static void announce(void)
{
    struct awdl_session *s=&radio_link.session;
    const u32 now=micros();
    unsigned char *frame=reserve(AWDL_ACTION_HEADER+AWDL_SYNC_BYTES,0,now,3*AWDL_TU);
    if (!frame) return;
    const u32 body=awdl_action_due(s,now,frame+AWDL_ACTION_HEADER,AWDL_SYNC_BYTES);
    if (body) submit(awdl_frame_action(s,radio_link.mac_seq,frame,AWDL_FRAME_MAX,body));
}

static void query(void)
{
    enum { BYTES=AWDL_DATA_HEADER+AWDL_MDNS_HEADER+AIRDROP_MDNS_QUERY_BYTES };
    struct awdl_session *s=&radio_link.session;
    const u32 now=micros();
    u32 room=0;
    for (u32 i=0;i<AWDL_NEIGHBORS;++i) {
        const u32 left=awdl_window_remaining(s,s->peers+i,now);
        if (left && (!room || left<room)) room=left;
    }
    unsigned char *frame=reserve(AWDL_QOS_HEADER+BYTES,0,now,room),dst[6];
    if (!frame) return;
    const u32 body=awdl_query_due(s,now,dst,frame+AWDL_QOS_HEADER,BYTES);
    if (body) submit(awdl_frame_data(s,radio_link.mac_seq,dst,frame,AWDL_FRAME_MAX,body));
}

static int send_tcp(struct awdl_tcp_port *port,const struct pbuf *packet)
{
    enum { HEADERS=AWDL_QOS_HEADER+AWDL_DATA_HEADER };
    struct awdl_session *s=&radio_link.session;
    const u32 now=micros(),bytes=packet->tot_len;
    if (bytes>AWDL_IPV6_MTU) return 0;
    unsigned char *frame=reserve(HEADERS+bytes,1,now,awdl_window_remaining(s,port->neighbor,now)),dst[6];
    if (!frame || pbuf_copy_partial(packet,frame+HEADERS,(u16_t)bytes,0)!=bytes) return 0;
    const u32 body=awdl_ipv6_tx(s,now,frame+HEADERS,bytes,dst,frame+AWDL_QOS_HEADER,AWDL_DATA_HEADER+bytes);
    return submit(awdl_frame_data(s,radio_link.mac_seq,dst,frame,AWDL_FRAME_MAX,body));
}

static int service(void)
{
    if (!active()) return 0;
    awdl_tcp_tick(millis());
    if (!receive()) {
        if (!radio_link.failed) radio_link.failed=SEND_ERR_RADIO;
        return 0;
    }
    announce();
    if (radio_link.tcp) airdrop_tcp_service();
    else if (collecting()) query();
    radio_link.radio->wait();
    return active();
}

static int poll_tcp(struct awdl_tcp_port *port)
{
    radio_link.tcp=port;
    return service();
}

static int next(struct airdrop_mdns_peer *peer)
{
    if (!peer || !radio_link.browsing || radio_link.tcp) return -1;
    for (u32 polls=0;polls<BROWSE_MS;++polls) {
        if (!service()) return -1;
        while (radio_link.count) {
            const u32 i=radio_link.head;
            radio_link.head=(i+1)%INBOX;
            --radio_link.count;
            const u32 now=micros();
            if (now-radio_link.inbox[i].received>=AWDL_EXPIRY ||
                awdl_generation(&radio_link.session,radio_link.inbox[i].peer.address,now)!=
                    radio_link.inbox[i].generation) continue;
            *peer=radio_link.inbox[i].peer;
            return 1;
        }
        if (!collecting()) break;
    }
    radio_link.browsing=0;
    return 0;
}

static int tcp_active(void)
{
    return active() && (radio_link.leaving || !radio_link.browsing || millis()-radio_link.discover_ms<DISCOVER_MS);
}

static int connect_peer(const struct airdrop_mdns_peer *peer,enum airdrop_purpose purpose)
{
    static struct airdrop_tcp_driver driver;
    if (radio_link.tcp) return 0;
    if (purpose==AIRDROP_FAREWELL) leave();
    if (!active()) return 0;
    driver=(struct airdrop_tcp_driver){&radio_link.session,millis,micros,tcp_active,poll_tcp,send_tcp,
                                      radio_link.radio->sending,radio_link.radio->rate};
    if (purpose==AIRDROP_DISCOVER) radio_link.discover_ms=millis();
    else radio_link.browsing=0;
    if (airdrop_tcp_connect(&driver,peer)) return 1;
    radio_link.tcp=0;
    return 0;
}

static void disconnect(void)
{
    if (radio_link.tcp) {
        const int stopped=!active();
        leave();
        airdrop_tcp_disconnect(stopped);
    }
    radio_link.leaving=0;
    radio_link.tcp=0;
}

static int stop(void)
{
    if (!radio_link.radio) return 1;
    disconnect();
    awdl_tcp_entropy(0);
    const int ok=!radio_link.attempted || radio_link.radio->stop();
    memset(&radio_link,0,sizeof(radio_link));
    return ok;
}

const struct airdrop_link *awdl_link_open(const struct awdl_backend *r)
{
    static const struct airdrop_link api={&radio_link.session,start,next,connect_peer,
        airdrop_tcp_read,airdrop_tcp_write,airdrop_tcp_lend,airdrop_tcp_acknowledged,
        disconnect,stop,millis,micros,service,error};
    if (radio_link.radio || !r || !r->ms || !r->micros || !r->active || !r->owned || !r->start || !r->stop ||
        !r->receive || !r->reserve || !r->send || !r->sending || !r->rate || !r->wait || !r->entropy ||
        !awdl_begin(&radio_link.session,r->address,r->channel,0)) return 0;
    radio_link.radio=r;
    return &api;
}
