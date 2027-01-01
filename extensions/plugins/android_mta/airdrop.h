/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_H
#define Z72_AIRDROP_H

#include "awdl_session.h"
#include "send_ipc.h"
#include "send_job.h"
#include "send_tls.h"

/* Anonymous Everyone-mode BLE advertising data. The caller supplies a
 * fresh three-byte tag for browsing. Returns the byte count or zero. */
enum { AIRDROP_WAKE_BYTES=27 };
u32 airdrop_ble_wake(unsigned char *out,u32 capacity,const unsigned char tag[3]);

/* What a connection is for. The last one also works for a few seconds after
 * the job has been stopped. */
enum airdrop_purpose { AIRDROP_DISCOVER, AIRDROP_UPLOAD, AIRDROP_FAREWELL };
/* The port owns one AWDL session and at most one TCP connection. start
 * runs awdl_begin and starts the BLE wake. Keep servicing action windows
 * and awdl_data_rx while browsing, waiting for selection and using TLS.
 * During browsing, send awdl_query_due and collect DNS-SD during awdl_data_rx.
 * next returns 1 for a current endpoint, 0 on timeout, negative on failure.
 * All TCP must use this same session, with bounded cancellable I/O. */
struct airdrop_link {
    struct awdl_session *session;
    /* wake is borrowed only for this call. Copy it for asynchronous use. */
    int (*start)(const unsigned char *wake,u32 wake_bytes);
    int (*next)(struct airdrop_mdns_peer *peer);
    int (*connect)(const struct airdrop_mdns_peer *endpoint,enum airdrop_purpose purpose);
    int (*read)(void *,unsigned char *,size_t);
    int (*write)(void *,const unsigned char *,size_t);
    /* Send from where the data lies. It must stay there until acknowledged
     * returns a position at or after end. Both return 0 when the connection
     * is gone. The first waits for space, the second for a millisecond. */
    int (*lend)(const unsigned char *data,u32 bytes,u32 *end);
    int (*acknowledged)(u32 *position);
    void (*disconnect)(void);
    int (*stop)(void);
    u32 (*now)(void); /* elapsed milliseconds */
    u32 (*micros)(void); /* AWDL session timeline */
    int (*service)(void); /* Run the link for about a millisecond. */
    u32 (*error)(void); /* Sticky sender outcome until stop, zero if healthy. */
};

/* Start the job that mta_sender_request describes in a task of its own. */
int airdrop_job_start(void);

/* Sender worker only. Called outside TLS I/O while waiting for another CPU. */
int airdrop_service(void);

enum { AIRDROP_PIN_BYTES=32 };
struct airdrop_receiver {
    struct airdrop_mdns_peer endpoint;
    unsigned char pin[AIRDROP_PIN_BYTES];
    char name[MTA_PEER_NAME_BYTES+1];
};

typedef u32 (*airdrop_choose)(const struct airdrop_receiver *,u32);
/* Stops the link before returning. */
u32 airdrop_run(const struct airdrop_link *link,const struct mta_send_job *job,
                volatile struct mta_send_job_report *report,struct airdrop_records *records,airdrop_choose choose);

br_sslio_context *airdrop_tls_connect(const struct airdrop_link *link,const struct mta_send_job *job,
                                     const struct mta_sender_tls_identity *identity,
                                     unsigned char pin[AIRDROP_PIN_BYTES],int check_pin,
                                     struct airdrop_records *records);
/* Send short text and JPEG slots in this order, without waiting for them. A
 * slot goes back through the job's consume_photo when it is encrypted. After
 * airdrop_tls_drain the receiver has everything. */
int airdrop_tls_write(const unsigned char *text,u32 bytes);
int airdrop_tls_photo(const unsigned char *photo,u32 bytes,const u32 *checks);
int airdrop_tls_drain(void);
/* One poll of the link that keeps this going. Returns 0 when it failed and
 * -1 when there is nothing to send. */
int airdrop_tls_service(void);
void airdrop_tls_report(volatile struct mta_send_job_report *report);
void airdrop_tls_clear(void);
int airdrop_receiver_name(const unsigned char *data,u32 bytes,char name[MTA_PEER_NAME_BYTES+1]);
int airdrop_discover(br_sslio_context *io,char name[MTA_PEER_NAME_BYTES+1]);
int airdrop_cancel(br_sslio_context *io,const char *transfer_id);
u32 airdrop_offer(br_sslio_context *io,const struct mta_send_job *job,const char *sender_id,
                  const char *transfer_id,volatile struct mta_send_job_report *report,
                  const struct airdrop_link *link);

#endif
