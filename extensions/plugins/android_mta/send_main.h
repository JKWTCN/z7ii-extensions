/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_MAIN_H
#define Z72_ANDROID_MTA_SEND_MAIN_H

#include "send_ipc.h"

int mta_sender_start_batch(const u32 *ids,u32 count);
/* The same through AirDrop. raw picks the NEF of each photo. */
int mta_airdrop_start_batch(const u32 *ids,u32 count,int raw);
/* Whether the current or last job is an AirDrop one. */
int mta_is_airdrop(void);
void mta_sender_cancel(void);
void mta_sender_select(u32 peer);
u32 mta_sender_phase(void);
u32 mta_sender_outcome(void);
u32 mta_sender_peers(struct mta_send_peer out[MTA_SEND_PEERS]);
int mta_sender_holds_wifi(void);
#ifdef Z72_AIRDROP_CONSOLE
struct mta_airdrop_test { u32 kind,channel,seconds,photos,receiver,token; };
int mta_airdrop_test(const struct mta_airdrop_test *test);
u32 mta_airdrop_token(void);
#endif
struct z72_diagnostic_log;
void mta_sender_diagnostics(struct z72_diagnostic_log *log);

#endif
