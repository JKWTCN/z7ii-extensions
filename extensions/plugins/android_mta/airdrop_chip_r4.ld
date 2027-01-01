/* SPDX-License-Identifier: MIT */
/* CYW43455C0 7.45.244 (408afbc CY), FWID 01-c7bff64e, the image that C 1.70
 * loads for access point mode. RAM starts at 0x198000, mask ROM at zero.
 * Stock code in this image reaches the four ROM routines. 0x1fa20c registers
 * wlc_ioctl, wlc_send_bar (0x1b2400) allocates and sends a frame, and
 * wlc_wpa_sup_eapol (0x1e07b2) draws its nonce. The Nexmon project publishes
 * the same addresses of wlc_ioctl and wlc_sendctl for this chip. */
wl_monitor = 0x19fd80;
pktfree = 0x19ec78;
wlc_sendpkt = 0x1ace5c;
memcpy = 0x199ee8;
monitor_after_vht = 0x1a3a0c;
wlc_ioctl = 0x0203b8;
wlc_frame_get_ctl = 0x02e84c;
wlc_sendctl = 0x031ce8;
wlc_getrand = 0x02ef5c;

SECTIONS {
    .call_send   0x19f58c : { *(.call_send) }
    .skip_vht    0x1a38de : { *(.skip_vht) }
    .code        0x1a38e4 : { *(.code) }
    .call_filter 0x1a3b88 : { *(.call_filter) }
    .call_drop   0x1aef3e : { *(.call_drop) }
    .handler     0x1fa2d4 : { *(.handler) }
    /DISCARD/ : { *(.ARM.*) *(.comment) *(.note*) }
}
ASSERT(SIZEOF(.code) <= 0x1a3a0c - 0x1a38e4, "AirDrop code exceeds the VHT-only block")
