/* SPDX-License-Identifier: MIT */
#include "airdrop_usb.h"
#include "send_ipc.h"
#include "send_main.h"
#include "usb_ptp.h"

/* A test service for a trusted computer, in console builds only. The request
 * is just queued here. The job starts once the computer has closed its PTP
 * session, and stops when it opens another one. tools/airdrop_console.py
 * sends the requests, tools/z72_dev.py log reads the results. */
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum { USB_AIRDROP=0x94e2, STATUS=0, RUN, PTP_OK=0x2001, PTP_INCOMPLETE=0x2007, PTP_BUSY=0x2019,
       PTP_BAD_PARAMETER=0x201d };

static void respond(const u32 *packet,u32 code,u32 phase)
{
    CALL(0x1063c4fdu,void,const u32 *,u32,u32,const void *,u32)(packet,code,0,0,phase);
}

/* STATUS, or RUN with kind | channel<<8 (0 lets the camera choose), seconds or
 * the number of photos, receiver name hash and a token that identifies this
 * job in its report. */
static int prepare(u32 context,const u32 *packet)
{
    (void)context;
    const u32 kind=packet[4]&255u,channel=packet[4]>>8,amount=packet[5];
    if (packet[0]==16 && packet[3]==STATUS) return 1;
    if (packet[0]==32 && packet[3]==RUN && kind>=AIRDROP_SEND && kind<=AIRDROP_ANNOUNCE &&
        (!channel || channel==6 || channel==44 || channel==149) && packet[7] && amount &&
        (kind==AIRDROP_SEND ? packet[6] && amount<=MTA_SEND_FILES : amount<=60)) return 1;
    respond(packet,PTP_BAD_PARAMETER,2);
    return 0;
}

static int execute(u32 context,const u32 *packet)
{
    (void)context;
    static _Alignas(64) u32 reply[16];
    if (packet[3]==RUN) {
        const u32 kind=packet[4]&255u;
        const struct mta_airdrop_test test={
            kind,packet[4]>>8,packet[5],kind==AIRDROP_SEND ? packet[5] : 1u,packet[6],packet[7]
        };
        if (!mta_airdrop_test(&test)) {
            respond(packet,PTP_BUSY,2);
            return 1;
        }
    }
    reply[0]=0x3244415au; /* ZAD2 */
    reply[1]=mta_sender_phase();
    reply[2]=mta_sender_outcome();
    reply[3]=mta_airdrop_token();
    CALL(0x1034f9edu,void,volatile void *,u32)(reply,sizeof(reply));
    const struct { u32 size; const void *data; } part={16,reply};
    const int sent=CALL(0x1063c5fdu,int,const u32 *,const void *,u32,u32)(packet,&part,1,2000);
    respond(packet,sent ? PTP_OK : PTP_INCOMPLETE,sent ? 0 : 1);
    return 1;
}

static const struct z72_ptp_operation operation={
    .opcode=USB_AIRDROP,.phase=1,.prepare=prepare,.execute=execute
};
void airdrop_usb_install(void) { z72_ptp_register(Z72_PTP_AIRDROP,&operation); }
