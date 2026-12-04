/* SPDX-License-Identifier: MIT */
#ifndef Z72_WIDE_AF_LIVE_DIAL_H
#define Z72_WIDE_AF_LIVE_DIAL_H

#include "code_copy.h"

enum {
    WIDE_DIAL_TASK=0xb1f7cf00u, WIDE_DIAL_TASK_NATIVE=0x1029ee75u,
    WIDE_DIAL_WORKER=0x1029ee74u, WIDE_DIAL_WORKER_SIZE=0x43c,
    WIDE_DIAL_PACKET=0x102a59e8u, WIDE_DIAL_PACKET_SIZE=0x19c,
    WIDE_DIAL_ROWS=0xb1816c9cu, WIDE_DIAL_STOCK=14,
    WIDE_DIAL_OVERLAY=0xb182389cu, WIDE_DIAL_OVERLAY_ALT=0xb18238c0u,
    WIDE_DIAL_OVERLAY_NATIVE=0x104ec0a3u, WIDE_DIAL_OVERLAY_ALT_NATIVE=0x104ec125u,
    WIDE_DIAL_UPDATE_OFFSET=0x1c, WIDE_DIAL_UNUSED=0x7fffffffu
};

static const z72_u32 wide_dial_worker_calls[][2]={
    {0x1029ee98u,0x102a68ffu}, {0x1029eeaau,0x10360d11u},
    {0x1029eeb4u,0x10360cf9u}, {0x1029eec0u,0x1029edcfu},
    {0x1029eec6u,0x1029eb8bu}, {0x1029eeceu,0x102a6093u},
    {0x1029eed4u,0x102a6013u}, {0x1029eedau,0x102a5f87u},
    {0x1029eee0u,0x1029e825u}, {0x1029eeecu,0x102a59e9u},
    {0x1029eef6u,0x1029bd63u}, {0x1029eefcu,0x102a6917u},
    {0x1029ef0cu,0x1036085bu}, {0x1029ef26u,0x103d3e3fu},
    {0x1029ef2eu,0x103606f5u}, {0x1029ef32u,0x1029ef33u}
};

static const z72_u32 wide_dial_packet_calls[][2]={
    {0x102a5a06u,0x10360bcfu}, {0x102a5a24u,0x10360b35u},
    {0x102a5a2eu,0x10299e3fu}, {0x102a5a40u,0x1029d05bu},
    {0x102a5a4eu,0x1029d28bu}
};

static _Alignas(32) unsigned char wide_dial_worker[WIDE_DIAL_WORKER_SIZE+sizeof(wide_dial_worker_calls)];
static _Alignas(32) unsigned char wide_dial_packet[WIDE_DIAL_PACKET_SIZE+sizeof(wide_dial_packet_calls)];
static int wide_dial_pending;
static z72_u32 wide_dial_waiting=1;

static z72_u32 wide_dial_photo(void)
{
    z72_u32 app=*(volatile unsigned char *)0xb1821b18u;
    if (app && app!=0x18 && app!=0x1a) return 0;
    z72_u32 active=WORD(0xb202f728u+4*app);
    return !WORD(0xb25519b8u) && !CALL(0x1063c7d5u,z72_u32,z72_u32)(0x168c) &&
        active==(!app ? 0xb1821b1cu : app==0x18 ? WIDE_DIAL_OVERLAY : WIDE_DIAL_OVERLAY_ALT);
}

static void wide_dial_dispatch(int main,int sub)
{
    if (*(volatile unsigned char *)WIDE_DIAL_MODE==WIDE_DIAL_AF_MODE && wide_dial_photo()) {
        z72_u32 focus=CALL(0x10360bcfu,z72_u32,z72_u32)(0x56b);
        if (focus==1 || focus==2) {
            z72_u32 swapped=CALL(0x10360bcfu,z72_u32,z72_u32)(0x1169)==1;
            int steps=swapped ? main : sub;
            if (steps) {
                /* The property worker keeps the focus-mode dial. The GUI task
                 * owns the custom geometry, icon atlas and SD configuration. */
                CALL(0x1029c951u,void,int,int)(swapped ? 0 : main,swapped ? sub : 0);
                __atomic_fetch_add(&wide_dial_pending,steps,__ATOMIC_RELEASE);
                return;
            }
        }
    }
    CALL(0x1029d05bu,void,int,int)(main,sub);
}

static void wide_dial_update(void)
{
    int steps=__atomic_exchange_n(&wide_dial_pending,0,__ATOMIC_ACQ_REL);
    if (!steps || !wide_dial_photo()) return;
    z72_u32 focus=CALL(0x1063c7d5u,z72_u32,z72_u32)(0x56b);
    if (focus!=1 && focus!=2) return;

    const volatile z72_u32 (*rows)[4]=(const volatile z72_u32 (*)[4])WIDE_DIAL_ROWS;
    z72_u32 area=CALL(0x1063c7d5u,z72_u32,z72_u32)(WIDE_AREA);
    z72_u32 wide=CALL(0x1063c7d5u,z72_u32,z72_u32)(WIDE_SUBJECT);
    z72_u32 automatic=CALL(0x1063c7d5u,z72_u32,z72_u32)(0x58b);
    z72_u32 preset=wide_af_active(),count=WIDE_DIAL_STOCK+2;
    z72_u32 enabled=(1u<<WIDE_DIAL_STOCK)|(1u<<(WIDE_DIAL_STOCK+1)),choices=2;
#ifdef Z72_SUBJECT_TRACKING
    if (tracking_available()) {
        enabled|=1u<<count++;
        ++choices;
        if (tracking_active()) preset=TRACK_SELECTION;
    }
#endif
#ifdef Z72_BIRD_AF
    if (wide_bird_available()) {
        /* Keep the logical tracking slot even when AF-S skips it. */
        enabled|=3u<<(WIDE_DIAL_STOCK+Z72_CFG_BIRD_WIDE-1u);
        count=WIDE_DIAL_STOCK+Z72_CFG_BIRD_AUTO;
        choices+=2;
        z72_u32 bird=wide_bird_active();
        if (bird) preset=bird;
    }
#endif
    z72_u32 current=count;
    for (z72_u32 row=0;row<WIDE_DIAL_STOCK;++row) {
        if (rows[row][3]) {
            enabled|=1u<<row;
            ++choices;
        }
        if (rows[row][0]==area && (rows[row][1]==WIDE_DIAL_UNUSED || rows[row][1]==wide) &&
            (rows[row][2]==WIDE_DIAL_UNUSED || rows[row][2]==automatic)) current=row;
    }
    if (preset) current=WIDE_DIAL_STOCK+preset-1;
    if (current==count) return;
    z72_u32 next=current;
    z72_u32 stride=steps<0 ? count-1 : 1;
    z72_u32 moves=steps<0 ? 0u-(z72_u32)steps : (z72_u32)steps;
    /* A disabled current row still needs one detent to reach the ring. */
    z72_u32 first=!(enabled&(1u<<current)),rounds;
    moves-=first;
    __asm__ (".arch_extension idiv\n\tudiv %0,%1,%2" : "=r"(rounds) : "r"(moves),"r"(choices));
    moves-=rounds*choices;
    moves+=first;
    for (z72_u32 move=0;move<moves;++move) {
        do {
            next+=stride;
            if (next>=count) next-=count;
        } while (!(enabled&(1u<<next)));
    }
    if (next==current) return;
    if (next>=WIDE_DIAL_STOCK) {
        wide_af_choose(next-WIDE_DIAL_STOCK+1);
    } else if (!wide_af_choose(0)) {
        z72_u32 target=rows[next][0];
        z72_u32 subject=target==WIDE_L ? rows[next][1] : target==6 ? rows[next][2] : 0;
        CALL(0x10601c37u,void,z72_u32)(100*target+subject);
    }
}

static void wide_dial_overlay_update(void)
{
    wide_dial_update();
    CALL(WIDE_DIAL_OVERLAY_NATIVE,void,void)();
}

static void wide_dial_overlay_alt_update(void)
{
    wide_dial_update();
    CALL(WIDE_DIAL_OVERLAY_ALT_NATIVE,void,void)();
}

static void wide_dial_install(void)
{
    z72_u32 task=WORD(WIDE_DIAL_TASK);
    if (!task) return;
    wide_dial_waiting=0;
    if (task!=WIDE_DIAL_TASK_NATIVE ||
        WORD(WIDE_DIAL_OVERLAY+WIDE_DIAL_UPDATE_OFFSET)!=WIDE_DIAL_OVERLAY_NATIVE ||
        WORD(WIDE_DIAL_OVERLAY_ALT+WIDE_DIAL_UPDATE_OFFSET)!=WIDE_DIAL_OVERLAY_ALT_NATIVE ||
        copy_code(wide_dial_worker,WIDE_DIAL_WORKER,WIDE_DIAL_WORKER_SIZE,0xaff38b70u) ||
        copy_code(wide_dial_packet,WIDE_DIAL_PACKET,WIDE_DIAL_PACKET_SIZE,0xb5f81af5u)) return;
    for (z72_u32 i=0;i<sizeof(wide_dial_packet_calls)/sizeof(wide_dial_packet_calls[0]);++i) {
        z72_u32 site=(z72_u32)wide_dial_packet+wide_dial_packet_calls[i][0]-WIDE_DIAL_PACKET;
        z72_u32 target=wide_dial_packet_calls[i][1];
        write_call(site,(z72_u32)wide_dial_packet+WIDE_DIAL_PACKET_SIZE+i*8,
                   target==0x1029d05bu ? (z72_u32)wide_dial_dispatch : target);
    }
    for (z72_u32 i=0;i<sizeof(wide_dial_worker_calls)/sizeof(wide_dial_worker_calls[0]);++i) {
        z72_u32 site=(z72_u32)wide_dial_worker+wide_dial_worker_calls[i][0]-WIDE_DIAL_WORKER;
        z72_u32 target=wide_dial_worker_calls[i][1];
        write_call(site,(z72_u32)wide_dial_worker+WIDE_DIAL_WORKER_SIZE+i*8,
                   target==0x102a59e9u ? (z72_u32)wide_dial_packet|1u : target);
        /* Tail-enter the original worker with its stack and LR intact. */
        if (target==0x1029ef33u) HALF(site+2)&=~0x4000u;
    }
    clean_code(wide_dial_packet,sizeof(wide_dial_packet));
    clean_code(wide_dial_worker,sizeof(wide_dial_worker));
    sync_code();
    WORD(WIDE_DIAL_OVERLAY+WIDE_DIAL_UPDATE_OFFSET)=(z72_u32)wide_dial_overlay_update;
    WORD(WIDE_DIAL_OVERLAY_ALT+WIDE_DIAL_UPDATE_OFFSET)=(z72_u32)wide_dial_overlay_alt_update;
    __atomic_store_n((volatile z72_u32 *)WIDE_DIAL_TASK,(z72_u32)wide_dial_worker|1u,__ATOMIC_RELEASE);
}

#endif
