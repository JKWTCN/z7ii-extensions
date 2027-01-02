/* SPDX-License-Identifier: MIT */
/* Secondary TU compiling the wrapped real extensions/plugins/movie_nlog/capture.c
 * together with lossless.h, pcm.h, record.h, and controls.h. */
#define Z72_TEST_EXTERN
#include "z72_mock_mmio.h"
#include "z72.h"

#define WORD(a) z72_mock_word(a)
#define HALF(a) z72_mock_half(a)
#define BYTE(a) z72_mock_byte(a)
#define CALL(a, r, ...) Z72_MOCK_CALL(a, r, __VA_ARGS__)

#define __attribute__(x)
#include "capture.c"
#undef __attribute__

void vp_nlog_reset_globals(void)
{
    encoder_pending = 0;
    terminal = 0;
    finished = 0;
    nef_event = 1;
    reap_busy = 0;
    session = OFF;
    stop_reason = 0;
    stage = IDLE;
    nlog_done_enabled = 0;
    mode_claimed = 0;
    split_choice = 0;
    range_active = 0;
    claimed_key = 0;
    file_cap = 0;
    current.fd = -1; current.first = 0; current.bytes = 0;
    tail.fd = -1; tail.first = 0; tail.bytes = 0;
    memset(&clip, 0, sizeof(clip));
    memset(&pcm, 0, sizeof(pcm));
    raster_event = 1;
    next_file = 0;
}

void vp_nlog_set_pending(u32 pend, u32 term, u32 sess, u32 busy_flag)
{
    encoder_pending = pend;
    terminal = term;
    session = sess;
    reap_busy = busy_flag;
}
u32 vp_nlog_get_pending(void) { return encoder_pending; }
int vp_nlog_reap_encoder(void) { return reap_encoder(); }
void vp_nlog_primary_complete(u32 code) { primary_complete(code, 0); }
void vp_nlog_second_complete(u32 code) { second_complete(code, 0); }
void vp_nlog_encoded(u32 code) { encoded(code, 0); }

int vp_nlog_valid_choice(u32 v) { return valid_choice(v); }
int vp_nlog_enable_capture(void) { return enable_capture(); }
int vp_nlog_disable_capture(void) { return disable_capture(); }
int vp_nlog_save_choice(u32 field, u32 row) { return save_choice(field, row); }
u32 vp_nlog_option_status(u32 field) { return option_status(field); }
void vp_nlog_set_split_choice(u32 s) { split_choice = s; }
void vp_nlog_set_enabled(int on, int claimed, int rng, u32 stg)
{
    nlog_done_enabled = (u32)on;
    mode_claimed = (u32)claimed;
    range_active = (u32)rng;
    stage = stg;
}
void vp_nlog_input(u32 packet) { input(packet); }
u32 vp_nlog_get_session(void) { return session; }
u32 vp_nlog_get_stop_reason(void) { return stop_reason; }
u32 vp_nlog_get_claimed_key(void) { return claimed_key; }

void vp_nlog_set_part(int cur_fd, u32 cur_first, unsigned long long cur_bytes,
                      int tail_fd, u32 tail_first, unsigned long long tail_bytes,
                      unsigned long long cap, u32 frames)
{
    current.fd = cur_fd; current.first = cur_first; current.bytes = cur_bytes;
    tail.fd = tail_fd; tail.first = tail_first; tail.bytes = tail_bytes;
    file_cap = cap;
    clip.frames = frames;
}
int vp_nlog_write_packet(u32 span)
{
    static _Alignas(64) unsigned char pkt_buf[64];
    struct packet *p = (struct packet *)(void *)pkt_buf;
    p->span = span;
    p->time = 1000u;
    return write_packet(p);
}
unsigned long long vp_nlog_get_file_cap(void) { return file_cap; }
int vp_nlog_get_current_fd(void) { return current.fd; }
int vp_nlog_get_tail_fd(void) { return tail.fd; }
void vp_nlog_begin_recording(u32 split)
{
    split_choice = split;
    begin_recording();
}
int vp_nlog_close_part_cur(void) { return close_part(&current); }
int vp_nlog_pcm_span(u32 addr, u32 bytes) { return pcm_span(addr, bytes); }
u32 vp_nlog_read_pcm(u32 *page, u32 first, u32 end, int finishing, unsigned long long max_bytes)
{
    return read_pcm(page, first, end, finishing, max_bytes);
}
void vp_nlog_set_pcm_state(u32 mode, long long next, u32 spill, void *frame_ptr)
{
    pcm.mode = mode;
    pcm.next = next;
    pcm.spill = spill;
    frame.data = frame_ptr;
}
int vp_nlog_service_pcm(int finishing) { return service_pcm(finishing); }
u32 vp_nlog_get_pcm_spill(void) { return pcm.spill; }
void vp_nlog_update_timer(u32 frames) { clip.frames = frames; update_timer(); }
void vp_nlog_restore_timer(void) { restore_timer(); }
void vp_nlog_capture_step(void) { capture_step(); }
void vp_nlog_card_step(void) { card_step(); }
void vp_nlog_finish_recording(void) { finish_recording(); }
u32 vp_nlog_selection(u32 field) { return selection(field); }
u32 vp_nlog_value(void) { return value(); }
int vp_nlog_install(void) { return install(); }
void vp_nlog_set_stream_state(u32 sess, u32 stop_r, u32 prod, u32 cons)
{
    session = sess;
    stop_reason = stop_r;
    produced = prod;
    consumed = cons;
}
void vp_nlog_set_table_state(void)
{
    /* Set bound() preconditions: nodes/slots non-matching triggers clean return. */
    range_active = 1u;
    stage = WARM;
}
