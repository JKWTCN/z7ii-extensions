/* SPDX-License-Identifier: MIT */
enum {
    ISP_RUNTIME=0xb238d458u, ISP_LOCK=ISP_RUNTIME+8u,
    ISP_IRQ_SLOT=0xb1801ed4u, ISP_IRQ_NATIVE=0x102e468bu,
    ISP_INPUT_BANKS=0x20380310u, ISP_INPUT_STATUS=0x20380350u,
    ISP_DONE_WINDOW_US=100000u, ISP_STOP_WINDOW_US=25000u,
    ISP_STOCK_SLOT_OFFSET=2u, ISP_EARLY_SLOT_OFFSET=4u
};

static struct {
    u32 done, raw_slot, row_lease, paused;
} isp_early;
static u32 isp_early_active,isp_early_started,isp_read_done;

static u32 isp_early_clock(void)
{
    unsigned long long time;
    CALL(0x103a30f1u,void,unsigned long long *)(&time);
    return (u32)time;
}

static u32 isp_early_elapsed(void)
{
    return isp_early_clock()-isp_early_started+1u;
}

static void isp_early_irq(u32 category,u32 cause)
{
    if (!category && cause==0xau && __atomic_load_n(&isp_early_active,__ATOMIC_ACQUIRE))
        __atomic_store_n(&isp_read_done,isp_early_elapsed(),__ATOMIC_RELEASE);
    CALL(ISP_IRQ_NATIVE,void,u32,u32)(category,cause);
}

static void isp_early_begin(void)
{
    if (clip_rate->format!=&hd || clip_rate->setting!=5u || clip_tv!=TV_1) return;
    isp_early=(typeof(isp_early)){0};
    isp_early_started=isp_early_clock();
    __atomic_store_n(&isp_read_done,0u,__ATOMIC_RELAXED);
    if (z72_movie_hook_replace(ISP_IRQ_SLOT,ISP_IRQ_NATIVE,(u32)isp_early_irq))
        __atomic_store_n(&isp_early_active,1u,__ATOMIC_RELEASE);
}

static u32 isp_row_source(u32 row,u32 offset)
{
    return z72_raw_slot_address((row+offset)%RAW_SLOT_COUNT);
}

static u32 isp_input_tail_slot(void)
{
    const u32 tail=WORD(ISP_INPUT_STATUS);
    for (u32 slot=0;slot<RAW_SLOT_COUNT;++slot)
        if (tail==z72_raw_slot_address(slot)+RAW_TAIL_OFFSET)
            return WORD(ISP_INPUT_STATUS+4u)==tail+0xa0u && WORD(ISP_INPUT_STATUS)==tail ? slot+1u : 0;
    return 0;
}

static int isp_early_lock(void)
{
    /* Native 0x103d5918 takes this lock by incrementing its waiter count.
     * Claim the uncontended -1 -> 0 path and leave the wait queue alone. */
    u32 free=~0u;
    return WORD(ISP_LOCK) && __atomic_compare_exchange_n(
        (u32 *)(ISP_LOCK+4u),&free,0u,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED);
}

static int isp_early_banks_match(void)
{
    for (u32 row=0;row<RAW_SLOT_COUNT;++row) {
        const u32 stock=isp_row_source(row,ISP_STOCK_SLOT_OFFSET);
        const u32 early=isp_row_source(row,ISP_EARLY_SLOT_OFFSET);
        for (u32 bank=0;bank<2u;++bank) {
            const u32 source=WORD(ISP_INPUT_BANKS+0x10u*bank+4u*row);
            if (source!=stock && (row+1u!=isp_early.row_lease || source!=early)) return 0;
        }
    }
    return 1;
}

static void isp_early_write_row(u32 row)
{
    const u32 source=isp_row_source(row,ISP_EARLY_SLOT_OFFSET);
    WORD(ISP_INPUT_BANKS+4u*row)=source;
    WORD(ISP_INPUT_BANKS+0x10u+4u*row)=source;
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Requires the ISP lock. If the native engine rebound the table, drop our
 * lease and leave its new configuration in place. */
static void isp_early_restore_row(void)
{
    if (!isp_early.row_lease) return;
    if (isp_early_banks_match()) {
        const u32 row=isp_early.row_lease-1u;
        const u32 early=isp_row_source(row,ISP_EARLY_SLOT_OFFSET);
        const u32 stock=isp_row_source(row,ISP_STOCK_SLOT_OFFSET);
        /* A bank can already show the stock address when the read completes.
         * Only return entries that still hold our address. */
        for (u32 bank=0;bank<2u;++bank) {
            const u32 entry=ISP_INPUT_BANKS+0x10u*bank+4u*row;
            if (WORD(entry)==early) WORD(entry)=stock;
        }
        __asm__ volatile("dsb sy" ::: "memory");
    } else isp_early.paused=1u;
    isp_early.row_lease=0u;
}

static int isp_early_timing(void)
{
    return recording() && !stopping() && !powering_off() && target_sensor() &&
        sensor_shutter_matches(clip_rate,TV_1);
}

static void isp_early_retire_row(void)
{
    if (!isp_early.row_lease || BYTE(CAPTURE_TYPE)!=RAW_TYPE || powering_off() || !isp_early_lock()) return;
    const u32 done=__atomic_load_n(&isp_read_done,__ATOMIC_ACQUIRE);
    const u32 elapsed=isp_early_elapsed()-done;
    if (BYTE(CAPTURE_TYPE)==RAW_TYPE && (!WORD(ISP_RUNTIME+4u) || (isp_input_tail_slot() &&
        (elapsed<=ISP_STOP_WINDOW_US || (elapsed<800000u && sensor_shutter_matches(clip_rate,TV_1))))))
        isp_early_restore_row();
    CALL(0x103d58fbu,void,u32)(ISP_LOCK);
}

static void isp_early_poll(void)
{
    if (!__atomic_load_n(&isp_early_active,__ATOMIC_ACQUIRE)) return;
    if (isp_early.paused) {
        isp_early_retire_row();
        return;
    }
    const u32 done=__atomic_load_n(&isp_read_done,__ATOMIC_ACQUIRE);
    if (!done || done==isp_early.done || isp_early_elapsed()-done>ISP_DONE_WINDOW_US ||
        !isp_early_timing() || supported_shutter(clip_rate)!=TV_1 ||
        !isp_early_lock()) return;

    const u32 raw=z72_raw_slot_at_tail(RAW_TAIL_OFFSET), input=isp_input_tail_slot();
    if (WORD(ISP_RUNTIME+4u) && isp_early_timing() && raw && input &&
        __atomic_load_n(&isp_read_done,__ATOMIC_ACQUIRE)==done &&
        isp_early_elapsed()-done<=ISP_DONE_WINDOW_US) {
        const int consecutive=isp_early.raw_slot && raw==isp_early.raw_slot%RAW_SLOT_COUNT+1u &&
            done-isp_early.done>=990000u && done-isp_early.done<=1010000u;
        const u32 source=isp_early.row_lease ? isp_row_source(isp_early.row_lease-1u,ISP_EARLY_SLOT_OFFSET) :
            z72_raw_slot_address(raw%RAW_SLOT_COUNT);
        const int expected=z72_raw_slot_address(input-1u)==source;
        if (isp_early.row_lease) {
            if (!consecutive || !expected) isp_early.paused=1u;
            isp_early_restore_row();
        }
        /* Use the completed sensor slot for the next ISP read. The sensor
         * will be writing the following slot during that read. */
        if (consecutive && expected && !isp_early.paused && isp_early_banks_match() &&
            z72_raw_slot_at_tail(RAW_TAIL_OFFSET)==raw) {
            isp_early_write_row(raw-1u);
            isp_early.row_lease=raw;
        }
        isp_early.raw_slot=expected ? raw : 0u;
        isp_early.done=done;
    }
    CALL(0x103d58fbu,void,u32)(ISP_LOCK);
}

static void isp_early_end(void)
{
    if (!__atomic_load_n(&isp_early_active,__ATOMIC_ACQUIRE)) return;
    isp_early.paused=1u;
    const u32 started=tick();
    while (isp_early.row_lease && BYTE(CAPTURE_TYPE)==RAW_TYPE && !powering_off()) {
        isp_early_retire_row();
        if (!isp_early.row_lease || tick()-started>=60u) break;
        sleep_ms(2u);
    }
    if (isp_early.row_lease && recording() && BYTE(CAPTURE_TYPE)==RAW_TYPE && !powering_off()) return;
    /* A stopped or replaced capture reinitializes both native banks. */
    isp_early.row_lease=0u;
    __atomic_store_n(&isp_early_active,0u,__ATOMIC_RELEASE);
    z72_movie_hook_replace(ISP_IRQ_SLOT,(u32)isp_early_irq,ISP_IRQ_NATIVE);
}
