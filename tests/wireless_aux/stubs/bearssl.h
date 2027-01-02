/* SPDX-License-Identifier: MIT */
/* Minimal BearSSL stub header for host-C non-crypto edge testing of
 * android_mta/send_wire.c and android_mta/send_tls.c. */
#ifndef Z72_TEST_BEARSSL_STUB_H
#define Z72_TEST_BEARSSL_STUB_H

#include <stddef.h>
#include <stdint.h>

#define BR_TLS12 0x0303u
#define BR_SSL_BUFSIZE_MONO 16384u
#define BR_OPT_NO_RENEGOTIATION 1u
#define BR_SSL_CLOSED 0x0001u
#define BR_EC_secp256r1 23

typedef struct { uint32_t dummy; } br_sha1_context;
typedef struct { uint32_t dummy; } br_sha256_context;
typedef struct { uint32_t dummy; } br_hash_class;
typedef struct { const void *vtable; uint32_t dummy; } br_hmac_drbg_context;
typedef struct { uint32_t dummy; } br_block_ctr_class;
typedef void (*br_ghash)(void *, const void *, const void *, size_t);
typedef struct { int curve; unsigned char *x; size_t xlen; } br_ec_private_key;
typedef struct { unsigned char *data; size_t data_len; } br_x509_certificate;
typedef struct { uint32_t dummy; } br_ec_impl;

typedef struct br_sslrec_out_class_ br_sslrec_out_class;
struct br_sslrec_out_class_ {
    size_t context_size;
    void (*max_plaintext)(const br_sslrec_out_class *const *ctx, size_t *start, size_t *end);
    unsigned char *(*encrypt)(const br_sslrec_out_class **ctx, int type, unsigned version,
                              void *data, size_t *len);
};

typedef struct br_sslrec_out_gcm_class_ br_sslrec_out_gcm_class;
struct br_sslrec_out_gcm_class_ {
    br_sslrec_out_class inner;
    void (*init)(const br_sslrec_out_gcm_class **ctx, const br_block_ctr_class *cipher,
                 const void *key, size_t key_bytes, br_ghash ghash, const void *iv);
};

typedef struct {
    union {
        const br_sslrec_out_gcm_class *out;
    } vtable;
    uint64_t seq;
} br_sslrec_gcm_context;

typedef struct {
    unsigned char *obuf;
    unsigned record_type_out;
    unsigned version_out;
    size_t max_frag_len;
    struct {
        const br_sslrec_out_class *vtable;
        br_sslrec_gcm_context gcm;
    } out;
} br_ssl_engine_context;

typedef struct {
    br_ssl_engine_context eng;
} br_ssl_server_context;

typedef struct {
    br_ssl_engine_context *engine;
} br_sslio_context;

extern const br_sslrec_out_gcm_class br_sslrec_out_gcm_vtable;
extern const br_sslrec_out_gcm_class br_sslrec_in_gcm_vtable;
extern const br_ec_impl br_ec_p256_m31;
extern const br_hash_class br_sha256_vtable;

int br_sslio_read_all(br_sslio_context *ctx, void *dst, size_t len);
int br_sslio_write_all(br_sslio_context *ctx, const void *src, size_t len);
int br_sslio_flush(br_sslio_context *ctx);
void br_sha1_init(br_sha1_context *ctx);
void br_sha1_update(br_sha1_context *ctx, const void *data, size_t len);
void br_sha1_out(const br_sha1_context *ctx, void *out);
void br_sha256_init(br_sha256_context *ctx);
void br_sha256_update(br_sha256_context *ctx, const void *data, size_t len);
void br_sha256_out(const br_sha256_context *ctx, void *out);
void br_ssl_server_init_minf2g(br_ssl_server_context *cc, const br_x509_certificate *chain,
                               size_t chain_len, const br_ec_private_key *sk);
void br_ssl_engine_set_gcm(br_ssl_engine_context *cc, const br_sslrec_out_gcm_class *in,
                           const br_sslrec_out_gcm_class *out);
void br_ssl_engine_set_ec(br_ssl_engine_context *cc, const br_ec_impl *impl);
void br_ssl_engine_set_versions(br_ssl_engine_context *cc, unsigned version_min, unsigned version_max);
void br_ssl_engine_add_flags(br_ssl_engine_context *cc, uint32_t flags);
void br_ssl_engine_set_buffer(br_ssl_engine_context *cc, void *buf, size_t buf_len, int bidi);
void br_ssl_engine_inject_entropy(br_ssl_engine_context *cc, const void *data, size_t len);
int br_ssl_server_reset(br_ssl_server_context *cc);
void br_sslio_init(br_sslio_context *ctx, br_ssl_engine_context *engine,
                   int (*low_read)(void *, unsigned char *, size_t), void *read_ctx,
                   int (*low_write)(void *, const unsigned char *, size_t), void *write_ctx);
unsigned br_ssl_engine_current_state(const br_ssl_engine_context *cc);
void br_hmac_drbg_init(br_hmac_drbg_context *ctx, const br_hash_class *dig, const void *seed, size_t seed_len);
size_t br_ec_keygen(const void *rng_ctx, const br_ec_impl *impl, br_ec_private_key *sk, void *kbuf, int curve);
void br_hmac_drbg_generate(br_hmac_drbg_context *ctx, void *out, size_t len);
size_t br_ec_compute_pub(const br_ec_impl *impl, br_ec_private_key *dummy, void *pk, const br_ec_private_key *sk);
size_t br_ecdsa_i31_sign_asn1(const br_ec_impl *impl, const br_hash_class *hf, const void *hash_value,
                              const br_ec_private_key *sk, void *sig);

#endif
