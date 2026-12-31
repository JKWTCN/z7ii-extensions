/* SPDX-License-Identifier: MIT */
/* Which processor takes each boosted picture.
 * The stock order of seven sometimes gives the second processor two pictures in
 * a row. In camera logs it hands a picture on 27 to 36 ms after the readout. The
 * boosted pace does not always leave that much: the camera once gave up waiting
 * for such a readout, and the picture was damaged. Take turns instead. */
enum {
    SAME_BURST_US=250000,               /* the first gaps of a silent burst are long */
    SECOND=0, MAIN_SIDE=1, MAIN_BUFFERS=0, SECOND_BUFFERS=0x50,
    ROOM=1, ON_SECOND=2, TURN_FLAGS=3
};

/* boosted: when the last boosted picture was asked for, or 0. dealt: when a
 * picture got its processor, with the flags above in its low bits. */
static u32 boosted,dealt;

static void turns(u32 on) { STORE(boosted,on ? micros()|1u : 0); }

static u32 last_turn(void)
{
    u32 last=LOAD(dealt);
    return micros()-(last&~(u32)TURN_FLAGS)<SAME_BURST_US ? last&TURN_FLAGS : 0;
}

/* The caller still picks the other side if this one has fewer than two free
 * buffers. That could again make it two in a row, so the boost ends for this
 * press while there is still room on both sides. */
__attribute__((used,noinline)) static u32 take_turns(u32 counter,u32 bytes)
{
    u32 now=micros(),start=LOAD(boosted),last=last_turn();
    u32 boost=start && now-start<SAME_BURST_US;
    u32 side=boost ? !(counter&1u) : CALL(0x103aea0fu,u32,u32)(counter);
    if (last&ON_SECOND) side=MAIN_SIDE; /* also when the boost ends within a burst */
    if (!boost) {
        STORE(dealt,0);
        return side;
    }
    u32 main=CALL(0x1030daf5u,u32,u32,u32)(MAIN_BUFFERS,bytes);
    u32 second=CALL(0x1030daf5u,u32,u32,u32)(SECOND_BUFFERS,bytes);
    u32 flags=main>=4 && second>=3 ? ROOM : 0;
    if (side==SECOND || main<2) flags|=ON_SECOND;
    STORE(dealt,(now&~(u32)TURN_FLAGS)|flags);
    return side;
}

/* r0 is the picture counter, r6 the size of one RAW buffer. */
__attribute__((naked)) static u32 take_turns_entry(void)
{
    __asm__ volatile("mov r1,r6\n b.w take_turns");
}
