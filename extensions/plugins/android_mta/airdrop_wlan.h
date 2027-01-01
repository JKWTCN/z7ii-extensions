/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRDROP_WLAN_H
#define Z72_AIRDROP_WLAN_H

struct z72_diagnostic_log;

/* Main processor, sender task only. Power up Nikon's Wi-Fi with the patched
 * radio image, and Bluetooth if asked, for one AirDrop job. Nothing else may
 * be using the wireless hardware, and nothing else may start to.
 *
 * usb is set for a job requested over USB. The cable then stays connected,
 * with the PTP session closed for the whole job. Other jobs start from
 * playback or the setup menu. */
int airdrop_wlan_begin(int usb,int bluetooth);
int airdrop_wlan_owned(void);
/* Always call this after begin, whatever it returned. Zero means that the
 * radio may still be on. Refuse further jobs until the camera restarts. */
int airdrop_wlan_end(void);
void airdrop_wlan_log(struct z72_diagnostic_log *log);
/* Forget the previous job's results. */
void airdrop_wlan_reset(void);
#ifdef Z72_AIRDROP_CONSOLE
/* Wait up to 3 s until the PTP session has been closed for a second. */
int airdrop_wlan_usb_quiet(void);
#endif

/* Supplied by the sender task. */
void mta_sender_wait(unsigned int ms);
int mta_sender_stopping(void);
#endif
