/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_RECORDS_H
#define Z72_AIRDROP_RECORDS_H

#include "probe.h"
#include "send_record.h"

/* The TLS records of an upload, with ChaCha20-Poly1305 or AES-128-GCM. The
 * wireless core orders them and the main processor encrypts them into this
 * ring, from a JPEG slot or, without one, from the short text in the order.
 * TCP sends them from here, so a record keeps its place until the receiver
 * has acknowledged it. The count of ordered records changes last. Each
 * processor writes only its own cache lines. */
enum { AIRDROP_RECORDS=16, AIRDROP_RECORD_TEXT=96, AIRDROP_CHACHA_HEADER=5 };
struct airdrop_records {
    _Alignas(64) struct {
        u32 ordered,header; /* AES records have a header of MTA_TLS_HEADER_BYTES. */
        unsigned char key[32],iv[12];
        struct {
            const unsigned char *photo;
            u32 bytes,crc,sequence;
            unsigned char text[AIRDROP_RECORD_TEXT];
        } job[AIRDROP_RECORDS];
    } order;
    _Alignas(64) struct { u32 finished,damaged; } progress;
    _Alignas(64) unsigned char data[AIRDROP_RECORDS]
        [(MTA_TLS_HEADER_BYTES+MTA_TLS_RECORD_BYTES+MTA_TLS_TAG_BYTES+63)&~63];
};

/* Main processor. Encrypts the next ordered record, if there is one. */
void airdrop_records_reset(struct airdrop_records *ring);
int airdrop_records_run(struct airdrop_records *ring);
u32 airdrop_records_ms(void);

#endif
