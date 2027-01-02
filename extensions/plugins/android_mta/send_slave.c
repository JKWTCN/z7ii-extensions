/* SPDX-License-Identifier: MIT */
#include "send_peer.h"
#include "slave_peer.h"

struct mta_tls_peer_mailbox mta_tls_slave_mailbox;

void mta_tls_slave_init(void)
{
    /* Publish both owners' zeroed control lines before the host exposes the directory. */
    z72_slave_peer_clean(&mta_tls_slave_mailbox,
                         __builtin_offsetof(struct mta_tls_peer_mailbox,record.data));
}

enum { MTA_SLAVE_BURST_TICKS=15u*48000u, MTA_SLAVE_BURST_FALLBACK_POLLS=15u };

static int slave_clock_ready(void)
{
    unsigned int mode,midr;
    __asm__ volatile("mrs %0, cpsr" : "=r"(mode));
    mode&=31u;
    if (mode!=0x13u && mode!=0x1fu) return 0;
    __asm__ volatile("mrc p15,0,%0,c0,c0,0" : "=r"(midr));
    return (midr&0xff00fff0u)==0x4100c070u;
}

static unsigned int slave_counter(void)
{
    unsigned int low,high;
    __asm__ volatile("isb\n\tmrrc p15,0,%0,%1,c14" : "=&r"(low),"=&r"(high) :: "memory");
    return low;
}

int mta_tls_slave_service(void)
{
    static unsigned int last,active_session,burst_active,burst_until,burst_polls;
    z72_slave_peer_invalidate(&mta_tls_slave_mailbox.session,64);
    const unsigned int session=mta_tls_slave_mailbox.session;
    if (session!=active_session) {
        mta_tls_clear_records();
        active_session=session;
        burst_active=0;
        burst_polls=0;
    }
    /* Finish a published request even if the master has already fallen back. */
    const int processed=mta_tls_process_record(&mta_tls_slave_mailbox.record,&last);
    if (!session && processed) mta_tls_clear_records();
    int acked_now=0;
    if (session && mta_tls_slave_mailbox.acknowledged!=session) {
        mta_tls_slave_mailbox.acknowledged=session;
        z72_slave_peer_clean(&mta_tls_slave_mailbox.acknowledged,64);
        acked_now=1;
    }
    if (!session) {
        burst_active=0;
        burst_polls=0;
        return 0;
    }
    const int timed=slave_clock_ready();
    if (processed || acked_now) {
        if (timed) {
            burst_until=slave_counter()+MTA_SLAVE_BURST_TICKS;
            burst_active=1;
        } else {
            burst_polls=MTA_SLAVE_BURST_FALLBACK_POLLS;
            burst_active=1;
        }
        return 1;
    }
    if (!burst_active) return 0;
    if (timed) {
        if ((int)(burst_until-slave_counter())>0) return 1;
    } else if (burst_polls) {
        --burst_polls;
        return 1;
    }
    burst_active=0;
    return 0;
}
