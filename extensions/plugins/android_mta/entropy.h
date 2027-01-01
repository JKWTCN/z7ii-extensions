/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_ENTROPY_H
#define Z72_ANDROID_MTA_ENTROPY_H

/* One LE Rand operation owned by the transfer worker. The controller may
 * complete a timed-out operation, so its node and callback outlive the call. */
struct mta_random_operation {
    void *next, *previous;
    volatile unsigned char command;
    unsigned char reserved[11];
    void *context;
    void (*complete)(void *,const unsigned char *);
};

static volatile unsigned char mta_random_data[8];
static volatile unsigned char mta_random_status;
static volatile unsigned char mta_random_done;
static volatile unsigned char mta_random_waiting;
static volatile unsigned char mta_random_in_flight;
static void mta_random_complete(void *context,const unsigned char *event);

static struct mta_random_operation mta_random_operation={
    .context=&mta_random_operation,.complete=mta_random_complete
};

_Static_assert(__builtin_offsetof(struct mta_random_operation,context)==0x14,"LE Rand context");
_Static_assert(__builtin_offsetof(struct mta_random_operation,complete)==0x18,"LE Rand callback");

static void mta_random_complete(void *context,const unsigned char *event)
{
    const u32 *words=(const u32 *)event;
    if (context!=&mta_random_operation || words[0]!=0x0e12u ||
        words[2]!=(u32)&mta_random_operation+0x0cu) return;
    CALL(0xb101dedbu,void,void)();
    mta_random_in_flight=0;
    if (mta_random_waiting) {
        mta_random_status=event[0x0c];
        for (u32 i=0;i<sizeof(mta_random_data);++i)
            mta_random_data[i]=mta_random_status ? 0 : event[0x1c+i];
        mta_random_done=1;
    }
    CALL(0xb101dee7u,void,void)();
}

static int mta_get_entropy(unsigned char *data,u32 bytes)
{
    unsigned char chunk[sizeof(mta_random_data)];
    for (u32 offset=0;offset<bytes;) {
        CALL(0xb101dedbu,void,void)();
        if (!mta_entropy_active() || mta_random_in_flight || mta_random_operation.command) {
            CALL(0xb101dee7u,void,void)();
            break;
        }
        mta_random_done=0;
        mta_random_status=1;
        mta_random_waiting=1;
        mta_random_in_flight=1;
        const u32 queued=CALL(0xb103e6ffu,u32,void *)(&mta_random_operation);
        if (queued!=2u) {
            mta_random_waiting=0;
            mta_random_in_flight=0;
        }
        CALL(0xb101dee7u,void,void)();
        if (queued!=2u) break;
        const u32 deadline=tick();
        while (!mta_random_done && mta_entropy_active() && tick()-deadline<1000u) delay();
        CALL(0xb101dedbu,void,void)();
        mta_random_waiting=0;
        const int finished=mta_random_done && !mta_random_status;
        if (finished) {
            for (u32 i=0;i<sizeof(mta_random_data);++i) chunk[i]=mta_random_data[i];
        }
        for (u32 i=0;i<sizeof(mta_random_data);++i) mta_random_data[i]=0;
        CALL(0xb101dee7u,void,void)();
        if (!finished) {
            mta_wipe(chunk,sizeof(chunk));
            break;
        }
        for (u32 i=0;i<sizeof(chunk);++i) {
            if (offset<bytes) data[offset++]=chunk[i];
        }
        mta_wipe(chunk,sizeof(chunk));
        if (offset==bytes && mta_entropy_active()) return 1;
    }
    CALL(0xb101dedbu,void,void)();
    mta_random_waiting=0;
    for (u32 i=0;i<sizeof(mta_random_data);++i) mta_random_data[i]=0;
    CALL(0xb101dee7u,void,void)();
    mta_wipe(chunk,sizeof(chunk));
    mta_wipe(data,bytes);
    return 0;
}

#endif
