/* SPDX-License-Identifier: MIT */
#include "airdrop.h"
#include "send_check.h"
#include <string.h>

/* Everyone mode peers can be self-signed. Bind /Ask to the exact leaf from
 * this selection's /Discover, and let TLS verify proof of the signing key on
 * both connections. This does not authenticate an Apple ID or a contact. */
struct peer_certificate {
    const br_x509_class *vtable;
    br_x509_decoder_context decoder;
    br_sha256_context hash;
    unsigned char *pin;
    int check_pin,received;
};
static struct {
    struct peer_certificate cert;
    br_ssl_client_context client;
    br_sslio_context io;
    unsigned char aes_key[MTA_TLS_KEY_BYTES];
    _Alignas(4) unsigned char buffer[BR_SSL_BUFSIZE_MONO+MTA_TLS_BUFFER_OFFSET];
} channel;
/* This side of the record ring. Records are ordered, sent and, once the
 * receiver has acknowledged them, free again. end is each record's position
 * in the TCP stream, offset its place in the photos. JPEG slots are taken
 * until the main processor has encrypted all their records. */
static struct {
    volatile struct airdrop_records *shared;
    const struct airdrop_link *link;
    const struct mta_send_job *job;
    int running;
    u32 ordered,sent,free,end[AIRDROP_RECORDS],offset[AIRDROP_RECORDS];
    struct { u32 last,bytes; } slot[MTA_SEND_SLOTS];
    u32 taken,released,moved,since;
    u32 photo_bytes,wait_ms,integrity,integrity_offset;
} ring;

static void start_chain(const br_x509_class **ctx,const char *server)
{
    (void)server;
    struct peer_certificate *cert=(struct peer_certificate *)ctx;
    cert->received=0;
    br_x509_decoder_init(&cert->decoder,0,0);
    br_sha256_init(&cert->hash);
}
static void start_cert(const br_x509_class **ctx,uint32_t bytes)
{
    (void)ctx;
    (void)bytes;
}
static void append(const br_x509_class **ctx,const unsigned char *data,size_t bytes)
{
    struct peer_certificate *cert=(struct peer_certificate *)ctx;
    if (cert->received) return;
    br_x509_decoder_push(&cert->decoder,data,bytes);
    br_sha256_update(&cert->hash,data,bytes);
}
static void end_cert(const br_x509_class **ctx)
{
    ((struct peer_certificate *)ctx)->received=1;
}
static unsigned end_chain(const br_x509_class **ctx)
{
    struct peer_certificate *cert=(struct peer_certificate *)ctx;
    unsigned char digest[AIRDROP_PIN_BYTES];
    if (!cert->received || !br_x509_decoder_get_pkey(&cert->decoder)) return BR_ERR_X509_INVALID_VALUE;
    br_sha256_out(&cert->hash,digest);
    if (!cert->check_pin) memcpy(cert->pin,digest,sizeof(digest));
    return memcmp(cert->pin,digest,sizeof(digest)) ? BR_ERR_X509_NOT_TRUSTED : 0;
}
static const br_x509_pkey *get_key(const br_x509_class *const *ctx,unsigned *usage)
{
    if (usage) *usage=BR_KEYTYPE_SIGN;
    return br_x509_decoder_get_pkey(&((struct peer_certificate *)ctx)->decoder);
}
static const br_x509_class peer_class={
    sizeof(struct peer_certificate),start_chain,start_cert,append,end_cert,end_chain,get_key
};

/* BearSSL only keeps its own form of the key. Note it for the main processor. */
static void start_aes(const br_sslrec_out_gcm_class **ctx,const br_block_ctr_class *cipher,
                      const void *key,size_t key_bytes,br_ghash ghash,const void *iv)
{
    memcpy(channel.aes_key,key,sizeof(channel.aes_key));
    br_sslrec_out_gcm_vtable.init(ctx,cipher,key,key_bytes,ghash,iv);
}
static const br_sslrec_out_gcm_class aes_class={.init=start_aes};

br_sslio_context *airdrop_tls_connect(const struct airdrop_link *link,const struct mta_send_job *job,
                                     const struct mta_sender_tls_identity *identity,
                                     unsigned char pin[AIRDROP_PIN_BYTES],int check_pin,
                                     struct airdrop_records *records)
{
    /* The camera encrypts ChaCha20 more than three times as fast as AES. */
    static const uint16_t suites[]={
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256
    };
    br_ssl_client_context *client=&channel.client;
    br_ssl_engine_context *engine=&client->eng;
    br_ssl_client_zero(client);
    br_ssl_engine_set_versions(engine,BR_TLS12,BR_TLS12);
    br_ssl_engine_add_flags(engine,BR_OPT_NO_RENEGOTIATION);
    br_ssl_engine_set_suites(engine,suites,sizeof(suites)/sizeof(*suites));
    br_ssl_engine_set_hash(engine,br_sha256_ID,&br_sha256_vtable);
    br_ssl_engine_set_prf_sha256(engine,br_tls12_sha256_prf);
    br_ssl_engine_set_default_rsavrfy(engine);
    br_ssl_engine_set_default_ecdsa(engine);
    br_ssl_engine_set_default_chapol(engine);
    br_ssl_engine_set_default_aes_gcm(engine);
    br_ssl_engine_set_gcm(engine,&br_sslrec_in_gcm_vtable,&aes_class);
    channel.cert.vtable=&peer_class;
    channel.cert.pin=pin;
    channel.cert.check_pin=check_pin;
    br_ssl_engine_set_x509(engine,&channel.cert.vtable);
    br_ssl_client_set_single_ec(client,&identity->certificate,1,&identity->key,BR_KEYTYPE_SIGN,
                                BR_KEYTYPE_EC,&br_ec_p256_m31,br_ecdsa_i31_sign_asn1);
    br_ssl_engine_set_buffer(engine,channel.buffer+MTA_TLS_BUFFER_OFFSET,BR_SSL_BUFSIZE_MONO,0);
    unsigned char seed[MTA_ENTROPY_BYTES];
    const int ready=job->entropy(job->context,seed,sizeof(seed));
    if (ready) br_ssl_engine_inject_entropy(engine,seed,sizeof(seed));
    mta_wipe(seed,sizeof(seed));
    if (!ready) return 0;
    br_sslio_init(&channel.io,engine,link->read,job->context,link->write,job->context);
    memset(&ring,0,sizeof(ring));
    ring.shared=records;
    ring.link=link;
    ring.job=job;
    if (!br_ssl_client_reset(client,0,0) || br_sslio_flush(&channel.io) ||
        !(br_ssl_engine_current_state(engine)&BR_SSL_SENDAPP)) return 0;
    return &channel.io;
}

/* One poll of the link. Sends every finished record and frees what is done. */
static int advance(void)
{
    enum { PATIENCE_MS=30000 };
    volatile struct airdrop_records *const shared=ring.shared;
    const u32 start=ring.link->now(),finished=shared->progress.finished;
    const int idle=ring.free==finished && ring.ordered!=finished;
    for (;ring.sent!=finished;++ring.sent) {
        const u32 place=ring.sent%AIRDROP_RECORDS;
        const u32 bytes=shared->order.header+shared->order.job[place].bytes+MTA_TLS_TAG_BYTES;
        if (!ring.link->lend((const unsigned char *)shared->data[place],bytes,ring.end+place)) return 0;
    }
    for (;ring.released!=ring.taken;++ring.released) {
        const u32 i=ring.released%MTA_SEND_SLOTS;
        if ((int)(finished-ring.slot[i].last)<0) break;
        ring.job->consume_photo(ring.job->context,ring.slot[i].bytes);
    }
    if (shared->progress.damaged) {
        ring.integrity=MTA_INTEGRITY_MAIN;
        ring.integrity_offset=ring.offset[finished%AIRDROP_RECORDS];
        return 0;
    }
    u32 position;
    if (!ring.link->acknowledged(&position)) return 0;
    while (ring.free!=ring.sent && (int)(position-ring.end[ring.free%AIRDROP_RECORDS])>=0) ++ring.free;
    const u32 now=ring.link->now();
    if (idle) ring.wait_ms+=now-start;
    if (ring.moved!=ring.sent+ring.free || ring.free==ring.ordered) {
        ring.moved=ring.sent+ring.free;
        ring.since=now;
    }
    return now-ring.since<PATIENCE_MS;
}

static int order(const unsigned char *photo,const unsigned char *text,u32 bytes,u32 crc)
{
    volatile struct airdrop_records *const shared=ring.shared;
    br_ssl_engine_context *const engine=&channel.client.eng;
    const unsigned suite=engine->session.cipher_suite;
    const int aes=suite==BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256 || suite==BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256;
    if (!ring.running) {
        const unsigned char *key=aes ? channel.aes_key : engine->out.chapol.key;
        const unsigned char *iv=aes ? engine->out.gcm.iv : engine->out.chapol.iv;
        const u32 key_bytes=aes ? sizeof(channel.aes_key) : sizeof(engine->out.chapol.key);
        const u32 iv_bytes=aes ? sizeof(engine->out.gcm.iv) : sizeof(engine->out.chapol.iv);
        /* What BearSSL still holds has lower sequence numbers. */
        if (br_sslio_flush(&channel.io)) return 0;
        for (u32 i=0;i<key_bytes;++i) shared->order.key[i]=key[i];
        for (u32 i=0;i<iv_bytes;++i) shared->order.iv[i]=iv[i];
        shared->order.header=aes ? MTA_TLS_HEADER_BYTES : AIRDROP_CHACHA_HEADER;
        ring.since=ring.link->now();
        ring.running=1;
    }
    while (ring.ordered-ring.free>=AIRDROP_RECORDS) if (!advance()) return 0;
    const u32 place=ring.ordered%AIRDROP_RECORDS;
    shared->order.job[place].photo=photo;
    shared->order.job[place].bytes=bytes;
    shared->order.job[place].crc=crc;
    shared->order.job[place].sequence=(u32)(aes ? engine->out.gcm.seq++ : engine->out.chapol.seq++);
    if (!photo) for (u32 i=0;i<bytes;++i) shared->order.job[place].text[i]=text[i];
    ring.offset[place]=ring.photo_bytes;
    shared->order.ordered=++ring.ordered;
    return 1;
}

int airdrop_tls_write(const unsigned char *text,u32 bytes)
{
    return bytes<=AIRDROP_RECORD_TEXT && order(0,text,bytes,0);
}

int airdrop_tls_photo(const unsigned char *photo,u32 bytes,const u32 *checks)
{
    const u32 first=ring.photo_bytes;
    for (u32 at=0;at<bytes;at+=MTA_TLS_RECORD_BYTES,++checks) {
        const u32 left=bytes-at,n=left<MTA_TLS_RECORD_BYTES ? left : MTA_TLS_RECORD_BYTES;
        ring.photo_bytes=first+at;
        if (!order(photo+at,0,n,*checks)) return 0;
    }
    ring.photo_bytes=first+bytes;
    const u32 i=ring.taken++%MTA_SEND_SLOTS;
    ring.slot[i].last=ring.ordered;
    ring.slot[i].bytes=bytes;
    return 1;
}

int airdrop_tls_drain(void)
{
    while (ring.free!=ring.ordered) if (!advance()) return 0;
    return 1;
}

int airdrop_tls_service(void)
{
    return ring.free==ring.ordered ? -1 : advance();
}

void airdrop_tls_report(volatile struct mta_send_job_report *report)
{
    report->main_tls_records=ring.sent;
    report->tls_reply_wait_ms=ring.wait_ms;
    report->integrity=ring.integrity;
    report->integrity_offset=ring.integrity_offset;
}

void airdrop_tls_clear(void)
{
    mta_wipe(&channel,sizeof(channel));
    memset(&ring,0,sizeof(ring));
}
