/* SPDX-License-Identifier: MIT */
#define PROBE_ARM_LABEL "RAW 4K profile: arm"
#define PROBE_MAGIC 0x50434b34u /* 4KCP */
#define PROBE_VERSION 49u
struct channel_sample {
    u32 stride, select, banks[8], status[4], config, config_stride, config_banks[8];
};

struct mode_sample {
    u32 progress_ms, type, encoder, format_selector, fps_num, fps_den;
    u32 irq, second_irq, mask, pending_stop, geometry[8], control;
    struct channel_sample channels[2];
    u32 final_index[2];
};
struct nvme_native_write { u32 bytes, write_ms, close_ms, io_commands; };
enum { NVME_ADMIN_ARMED, NVME_ADMIN_STARTED, NVME_ADMIN_PRE_FRAME, NVME_ADMIN_FIRST_WRITE,
       NVME_ADMIN_CLOSED, NVME_ADMIN_STANDBY, NVME_ADMIN_POINTS };
enum { NVME_ADMIN_UNAVAILABLE=1, NVME_ADMIN_BUSY, NVME_ADMIN_SAMPLED };
struct nvme_admin_command { u32 cdw0, nsid, cdw10, cdw11, cdw12, completion; };
struct nvme_admin_snapshot {
    u32 status, movie_ms, phases, next_cid, command_mask;
    struct nvme_admin_command command[2];
};

static _Alignas(64) struct {
    u32 magic, version, target, bytes, tails, missed, sampled;
    struct mode_sample frames[48];
    u32 requested,free_bytes[2],largest_block[2],allocated_slots[2];
    u32 single_transfers,split_transfers,last_channels,late_channels,completion_ms;
    u32 raster_requests,raster_rows,raster_result,raster_observed_ms;
    u32 bulk_bytes,bulk_ms,edge_ms;
    struct {
        u32 requests,handler,sector_bytes,lock_ms,locked_ms;
        u32 data_calls,data_bytes,data_ms,max_sectors,other_calls,other_ms;
        u32 reader,read_calls,read_ms,device_write;
    } volume;
    struct {
        u32 settings,factory,descriptor_valid,descriptor_slot;
        u32 adapter,observed_calls,io_commands,io_alignment,command_bytes;
    } route;
    struct {
        u32 sync_calls,sync_ms,uncached_calls,control_bytes,control_ms,range_calls,range_bytes,range_ms;
        u32 scoped_calls,other_large_calls,other_large_ms;
    } cache;
    struct {
        u32 scoped_calls, writes, bytes, write_ms, max_write_ms, largest_write;
        u32 flushes, flush_ms, max_flush_ms, failures;
        u32 bytes_high, bulk_bytes_high, payload_bytes_high;
    } nvme;
    struct {
        u32 ordinal, elapsed_ms, bulk_ms, reads, payload_calls, other_writes;
        u32 writes, write_ms, flushes, flush_ms;
    } slow_write;
    struct {
        u32 method, writes, write_ms, max_write_ms, wait_failures;
    } nvme_wait;
    struct {
        u32 signaled, polling, last_error_stage, last_error_ordinal, last_error_result;
    } nef;
    struct {
        u32 last_ms, max_ms, accepted_late;
    } nef_deadline;
    struct {
        u32 elapsed_ms, code, token, slot, validation, ordinal, backfilled;
    } nef_terminal;
    struct {
        u32 index,previous_end,open_progress_ms;
    } nef_segment;
    struct {
        u32 candidates,hits,prefetch_calls,prefetch_sectors,retries,invalidations;
        u32 slow_candidates,slow_hits,slow_prefetch_calls;
    } bitmap;
    struct {
        u32 stage,control_offset,before,applied,restored,write_ms,submit_ms,flush_ms;
        u32 completed,mismatches,last_error;
    } nvme_mrrs;
    struct { u32 largest_frame, direct_frames; } nef_output;
    struct { u32 standby; struct nvme_native_write io; } nvme_native_file;
    struct {
        u32 stage, version, error, completion, temperature, warning, warning_limit, critical_limit;
        u32 warning_minutes, critical_minutes, thermal_transitions[2];
    } nvme_health;
    struct { u32 payload_limit, combined_request, scratch_largest_block; } nef_buffers;
    struct nvme_admin_snapshot nvme_admin[NVME_ADMIN_POINTS];
    struct mxic_record_metrics {
        u32 checked,windows,confirmed,restored,handoffs,faults,bytes,ms;
        struct mxic_record_snapshot { u32 control,a,b,group; } first,last;
    } mxic_record;
    u32 mxic_bytes_high,cache_range_bytes_high;
    struct { u32 base,total,block,slots,source,bytes; } pcm_pool;
    struct { u32 locks,reuses,max_hold_ms; } write_batch;
    struct {
        u32 workers,file_seen,volume_calls,writes,bytes,ms,overlap_ms,native_overlap_ms,max_overlap_ms;
        u32 max_wait_ms,mov_ms_in_max_wait;
        struct mxic_record_metrics mxic;
    } mov_io;
    struct { u32 sealed,produced,written,reason,last_ordinal,failure,pcm_partial,mov_high,mov_mxic_high; } session;
    struct { u32 opened,closed,operation,result; } segment_files;
    struct { u32 selection,cap_low,cap_high,submitted_ms,callback_ms; } recording;
    struct { u32 type,num,den,width,height,stride,format,progress; } source;
    struct { u32 late_submits,late_completions,prepare_cursor,jitter_blocks,pcm_errors,
                 previous_slot,slot,elapsed,previous_bytes; } handoff;
    struct {
        u32 address,attempts,ready,used,missed,last_ordinal,last_result,max_copy_ms,max_wait_ms;
    } prefetch;
    struct { u32 racing,live_saved,retries,recovered,last_ordinal,last_reason; } backup;
    struct { u32 nef_frames,packed_frames,packed_written,overlaps,max_overlap_ms; } mixed;
    struct { u32 frames,last_ordinal,last_reason; } dropped;
    struct { u32 accepted,raw_result,cursor; } raster_boundary;
    struct { u32 choice,mixed_active; } compression;
} log;
static void reset_profile_log(void)
{
    CALL(0x10361035u,void,void *,u32)(&log,sizeof(log));
    log.magic=PROBE_MAGIC;
    log.version=PROBE_VERSION;
    log.target=Z72_TARGET;
    log.bytes=sizeof(log);
}

static void read_channel(struct channel_sample *ch,u32 hw,u32 sw)
{
    ch->stride=WORD(hw+8u);
    ch->select=WORD(hw+0x3cu);
    ch->config=HALF(sw);
    ch->config_stride=HALF(sw+0x1au);
    for (u32 i=0;i<8u;++i) {
        ch->banks[i]=WORD(hw+0x50u+4u*i);
        ch->config_banks[i]=WORD(sw+0x24u+4u*i);
    }
    for (u32 i=0;i<4u;++i) ch->status[i]=WORD(hw+0x70u+4u*i);
}
static void record_tail(u32 first,u32 second,u32 mask)
{
    ++log.tails;
    if (log.sampled>=sizeof(log.frames)/sizeof(log.frames[0]) || BYTE(0xb1811788u)!=1u) return;
    const u32 progress=WORD(0xb1f58f44u), encoder=BYTE(0xb181176cu);
    if (!raw_start_ready(progress) || (encoder!=1u && encoder!=2u)) return;
    struct mode_sample *s=&log.frames[log.sampled];
    s->progress_ms=progress;
    s->type=BYTE(CAPTURE_TYPE);
    s->encoder=encoder;
    s->format_selector=BYTE(0xb1f598c8u+0x6cu);
    s->fps_num=WORD(0xb1f59958u+4u);
    s->fps_den=WORD(0xb1f59958u+8u);
    s->irq=first;
    s->second_irq=second;
    s->mask=mask;
    s->pending_stop=WORD(PENDING_STOP);
    for (u32 i=0;i<8u;++i) s->geometry[i]=WORD(GEOMETRY+4u*i);
    s->control=WORD(GEOMETRY+0x2cu);
    read_channel(&s->channels[0],PRIMARY,0xb26b48fcu);
    read_channel(&s->channels[1],PREVIEW,PREVIEW_CONFIG);
    s->final_index[0]=WORD(PRIMARY+0x74u);
    s->final_index[1]=WORD(PREVIEW+0x74u);
    ++log.sampled;
}
