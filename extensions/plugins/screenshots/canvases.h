/* SPDX-License-Identifier: MIT */
/* Production builds keep compact attempt/GUI logs, no per-canvas dumps. */
enum { CANVAS_BYTES=33*24 };
static u32 canvas_dropped;
static int readable(u32 p,u32 size);
static int registry_readable(u32 p)
{
    /* Native low graphics heap mapping: archived native registry 1620a900.
     * Ordinary RAM/ROM validation alone excludes this allocation. Limit this
     * exception to registry metadata, never general pixel/descriptor reads. */
    return !(p&3u) && ((p>=0x16000000u && p<=0x16da0000u-CANVAS_BYTES) || readable(p,CANVAS_BYTES));
}
static void canvas_observe(const struct attempt *a) { (void)a; }
static void canvas_complete(u32 id,u32 why) { (void)id;(void)why; }
static void canvas_log_flush(void) {}
