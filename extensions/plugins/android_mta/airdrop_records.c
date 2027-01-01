/* SPDX-License-Identifier: MIT */
#include "airdrop_records.h"
#include "send_check.h"
#pragma GCC visibility push(hidden)
#include "bearssl.h"
#include <string.h>

#ifdef Z72_TLS_REPLAY
/* On the host both processors share coherent memory. */
#define CLEAN(address,bytes) ((void)(bytes))
#define INVALIDATE(address,bytes) ((void)(bytes))
#define NOW() 0u
#else
#define CLEAN ((void (*)(const void *,size_t))0x1034f9edu)
#define INVALIDATE ((void (*)(const void *,size_t))0x1034fa29u)
#define NOW ((u32 (*)(void))0x1062e59du)
#endif

static br_sslrec_gcm_context aes;
static u32 busy_ms;
u32 airdrop_records_ms(void) { return busy_ms; }

/* Before and after each job, while the wireless core leaves the ring alone. */
void airdrop_records_reset(struct airdrop_records *ring)
{
    volatile unsigned char *order=(volatile unsigned char *)&ring->order;
    for (size_t i=0;i<sizeof(ring->order);++i) order[i]=0;
    volatile unsigned char *secret=(volatile unsigned char *)&aes;
    for (size_t i=0;i<sizeof(aes);++i) secret[i]=0;
    ring->progress.finished=ring->progress.damaged=0;
    busy_ms=0;
    CLEAN(&ring->order,sizeof(ring->order));
    CLEAN(&ring->progress,sizeof(ring->progress));
}

/* RFC 7905 and RFC 5246 §6.2.3.3 */
static void encrypt_chacha(unsigned char *record,u32 bytes,u32 sequence,const unsigned char *key,
                           const unsigned char *iv)
{
    const unsigned char size[2]={bytes>>8,bytes},count[4]={sequence>>24,sequence>>16,sequence>>8,sequence};
    const unsigned char aad[13]={[4]=count[0],count[1],count[2],count[3],23,3,3,size[0],size[1]};
    unsigned char nonce[12];
    for (u32 i=0;i<sizeof(nonce);++i) nonce[i]=iv[i]^(i<8 ? 0 : count[i-8]);
    record[0]=23;
    record[1]=record[2]=3;
    record[3]=(bytes+MTA_TLS_TAG_BYTES)>>8;
    record[4]=bytes+MTA_TLS_TAG_BYTES;
    unsigned char *text=record+AIRDROP_CHACHA_HEADER;
    br_poly1305_ctmul_run(key,nonce,text,bytes,aad,sizeof(aad),text+bytes,br_chacha20_ct_run,1);
}

/* The AES code of send_record.c. Writes the header in front of the text. */
static void encrypt_aes(unsigned char *text,u32 bytes,u32 sequence)
{
    size_t size=bytes;
    aes.seq=sequence;
    br_sslrec_out_gcm_vtable.inner.encrypt((const br_sslrec_out_class **)&aes.vtable.out,23,BR_TLS12,text,&size);
}

int airdrop_records_run(struct airdrop_records *ring)
{
    const u32 finished=ring->progress.finished,start=NOW();
    INVALIDATE(&ring->order,sizeof(ring->order));
    if (*(volatile u32 *)&ring->order.ordered==finished || ring->progress.damaged) return 0;
    /* The cache may have loaded the job before the count. */
    INVALIDATE(&ring->order,sizeof(ring->order));
    const u32 place=finished%AIRDROP_RECORDS,bytes=ring->order.job[place].bytes,header=ring->order.header;
    const unsigned char *const photo=ring->order.job[place].photo;
    unsigned char *record=ring->data[place],*text=record+header;
    const int fits=bytes && bytes<=(photo ? MTA_TLS_RECORD_BYTES : AIRDROP_RECORD_TEXT) &&
        (header==AIRDROP_CHACHA_HEADER || header==MTA_TLS_HEADER_BYTES);
    if (fits) memcpy(text,photo ? photo : ring->order.job[place].text,bytes);
    if (!fits || (photo && mta_photo_crc(text,bytes)!=ring->order.job[place].crc)) ring->progress.damaged=1;
    else {
        const u32 sequence=ring->order.job[place].sequence;
        if (header==AIRDROP_CHACHA_HEADER) encrypt_chacha(record,bytes,sequence,ring->order.key,ring->order.iv);
        else {
            if (!finished) br_sslrec_out_gcm_vtable.init(&aes.vtable.out,&br_aes_ct_ctr_vtable,ring->order.key,
                                                         MTA_TLS_KEY_BYTES,br_ghash_ctmul,ring->order.iv);
            encrypt_aes(text,bytes,sequence);
        }
        CLEAN(record,sizeof(ring->data[0]));
        ring->progress.finished=finished+1;
    }
    CLEAN(&ring->progress,sizeof(ring->progress));
    busy_ms+=NOW()-start;
    return 1;
}

#ifndef Z72_TLS_REPLAY
#define memcpy __builtin_memcpy
#include "symcipher/chacha20_ct.c"
#include "symcipher/poly1305_ctmul.c"
#undef memcpy
#endif
#pragma GCC visibility pop
