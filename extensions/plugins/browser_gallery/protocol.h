/* SPDX-License-Identifier: MIT */
#ifndef Z72_BROWSER_GALLERY_PROTOCOL_H
#define Z72_BROWSER_GALLERY_PROTOCOL_H

#define GALLERY_PORT 80u
#define GALLERY_PORT_TEXT "80"
#define GALLERY_CHUNK 65536u
#define GALLERY_SLOT_BYTES (GALLERY_CHUNK+64u)
#define GALLERY_SLOTS 2u
#define GALLERY_NAME_BYTES 32u
#define GALLERY_THUMB_BATCH 6u
#define GALLERY_ZIP_FILES 128u

enum gallery_route { GALLERY_HOME, GALLERY_LIST, GALLERY_THUMB, GALLERY_PREVIEW,
                     GALLERY_JPG, GALLERY_NEF, GALLERY_VIEW_JPG, GALLERY_THUMBS,
                     GALLERY_ZIP, GALLERY_DIRECT, GALLERY_DIRECT_STATUS,
                     GALLERY_REFERENCE, GALLERY_REFERENCE_UPLOAD, GALLERY_MISSING };
enum gallery_status { GALLERY_OFF, GALLERY_WAIT_AP, GALLERY_LISTEN, GALLERY_SERVE,
                      GALLERY_SOCKET_ERROR, GALLERY_TASK_ERROR };
enum gallery_buffer { GALLERY_BUFFER_UNUSED, GALLERY_BUFFER_NATIVE, GALLERY_BUFFER_LARGE };
enum gallery_flags { GALLERY_META=1u, GALLERY_ARCHIVE=2u, GALLERY_LARGE=4u };
enum { GALLERY_RATING_SHIFT=3, GALLERY_PROTECTION_SHIFT=6, GALLERY_CARD_SHIFT=8 };

/* The main CPU invalidates request/state lines written by the uncached ARM926.
 * Each side publishes only its own cache lines. A request's slot space stays
 * reserved until the receiver has sent or abandoned it and the producer has
 * closed its file and acknowledged release. */
struct gallery_control {
    volatile unsigned int epoch; /* Odd while enabled. */
};
struct gallery_request {
    volatile unsigned int serial, epoch, route, value, flags, consumed, cancelled;
    volatile unsigned int dates; /* Packed start date in low 16 bits, end date in high 16 bits. */
};
struct gallery_response {
    volatile unsigned int serial, status, length, produced, failed, released;
    char name[GALLERY_NAME_BYTES];
    volatile unsigned int send_address;
};
struct gallery_state {
    volatile unsigned int stage, network, large_in_use, download_buffer;
    volatile unsigned int last_activity_tick, aux_tick;
};

_Static_assert(sizeof(struct gallery_response)<=64,"Gallery response fits its cache line");
_Static_assert(sizeof(struct gallery_state)<=64,"Gallery state fits its cache line");

#endif
