/* SPDX-License-Identifier: MIT */
#include "movie_raster.h"

enum { RASTER_PENDING=1u<<RAW_DMA_CHANNELS };
static u32 raster_submitted;

static u32 raster_reap(u32 timeout)
{
    const u32 events=raster_wait(timeout);
    if (!events) return RAW_COPY_TIMEOUT;
    log.raster_result=(events&2u) ? RASTER_FAILURE : RASTER_SUCCESS;
    log.raster_observed_ms=tick()-raster_submitted;
    publish(&dma_pending_channel,0);
    return (events&2u) ? RAW_DMA_ERROR : RAW_COPY_OK;
}

static u32 raster_copy_rows(u32 dest,u32 source,u32 stride,u32 rows,u32 start,int sliced)
{
    if (!raster_ready()) return RAW_DMA_BUSY;
    /* The original sliced path gives priority clients a scheduling point. */
    if (sliced) {
        if ((int)WORD(RASTER_GATE)<=0 || !CALL(0x10360f2fu,int,u32,u32)(RASTER_GATE,1u))
            return RAW_DMA_BUSY;
        CALL(0x10360f13u,void,u32)(RASTER_GATE);
    }
    if (!CALL(0x10360f2fu,int,u32,u32)(RASTER_LOCK,1u)) return RAW_DMA_BUSY;
    u32 result=RAW_COPY_TIMEOUT;
    if (z72_mode==&z72_uhd && nef_capture_stopping()) result=NEF_STOPPING;
    else
    if (tick()-start<RAW_COPY_MS) {
        raster.format=1;
        raster.src_pitch=raster.dst_pitch=raster.width=(unsigned short)stride;
        raster.rows=(unsigned short)rows;
        raster.source=source;
        raster.dest=dest;
        raster_submitted=tick();
        ++log.raster_requests;
        log.raster_rows=rows;
        log.raster_result=log.raster_observed_ms=0;
        CALL(0x103610d3u,void,u32 *,u32)(&raster_event,3u);
        publish(&dma_pending_channel,RASTER_PENDING);
        CALL(0x10389f7du,void,void *)(&raster_message);
        u32 elapsed=tick()-start;
        result=raster_reap(elapsed<RAW_COPY_MS ? RAW_COPY_MS-elapsed : 0u);
    }
    /* Other native requests use their own descriptors. Our callback never
     * signals the native shared completion event after releasing this lock. */
    CALL(0x10360f13u,void,u32)(RASTER_LOCK);
    return result;
}
