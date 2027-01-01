/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_WIRE_H
#define Z72_AIRDROP_WIRE_H

#include "send_photo.h"

enum { AIRDROP_ASK_BYTES=2048 };

/* The sender is a 12-digit lowercase hex service ID. Use the same canonical
 * UUID in the Ask dictionary and the Upload TransferID header. */
u32 airdrop_ask(const struct mta_send_file *files,u32 count,const char *sender_id,
                const char *transfer_id,unsigned char *out,u32 capacity);

/* The message that ends this transfer early. */
u32 airdrop_cancelled(const char *transfer_id,unsigned char *out,u32 capacity);

/* Both length functions return zero for an invalid batch. The archive length
 * includes DVZip framing. HTTP TotalBytes counts only original media bytes. */
u32 airdrop_archive_bytes(const struct mta_send_file *files,u32 count);

struct airdrop_stream {
    void *ctx;
    /* Both writers return 1 after accepting all bytes, or 0 on error.
     * write_media takes over the JPEG slot that read returned. */
    int (*write)(void *ctx,const void *bytes,u32 n);
    int (*write_media)(void *ctx,const void *bytes,u32 n,const u32 *checks);
    const void *(*read)(void *ctx,const u32 **checks);
};

int airdrop_archive(const struct mta_send_file *files,u32 count,const struct airdrop_stream *stream);

#endif
