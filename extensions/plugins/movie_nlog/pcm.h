/* SPDX-License-Identifier: MIT */
/* C 1.70: 1038DD72 -> 1038E8B6 publishes a descriptor at the start of
 * each block. Like movie_raw, use only slots with a successor, under the
 * native mutex. The N-Log card task owns the cursor and both file handles. */
enum { PCM_RING=0xb21e26f0u, PCM_MUTEX=0xb1864708u, PCM_POOL=0xb1f720a4u,
       PCM_PAIRS=48000u/NLC_FPS, PCM_MAX=0x17760u };
_Static_assert(64u+PCM_MAX<=PCM_PAGE,"PCM page capacity");
static struct {
    long long next,origin;
    u32 stamp,slot,pairs,mode,spill;
} pcm;

static void reset_pcm(void)
{
    pcm.next=pcm.origin=0;
    pcm.stamp=pcm.slot=pcm.pairs=pcm.spill=0;
    /* Same microphone selection as 1038E11E. Never start a recorder or
     * enable a disabled microphone to obtain audio. */
    pcm.mode=CALL(0x10100491u,u32,u32)(0x1668u)&255u;
}

static int pcm_span(u32 addr,u32 bytes)
{
    const u32 base=WORD(PCM_POOL),size=WORD(PCM_POOL+4u);
    return size==5u*PCM_MAX && WORD(PCM_POOL+8u)==PCM_MAX && WORD(PCM_POOL+12u)==5u &&
           base>=0xb7d00000u && base<=0xbaa00000u-size && !(base&63u) &&
           bytes && bytes<=PCM_MAX && !((bytes|addr)&3u) && addr>=base && addr-base<=size-bytes;
}

/* Return one NLA1 packet. Its offset counts stereo pairs from the first
 * video frame of this part. A boundary may bisect a native descriptor.
 * Never advance pcm.next beyond what fits within max_bytes. */
static u32 read_pcm(u32 *page,u32 first,u32 end,int finishing,unsigned long long max_bytes)
{
    const u32 head=WORD(PCM_RING+0x60u),valid=WORD(PCM_RING+0x64u);
    if (head>=4u || valid<2u || valid>4u) return 0;
    u32 max_pairs=0xffffffffu;
    if (file_cap) {
        if (max_bytes<ALIGNMENT) return 0;
        const u32 cap_bytes=max_bytes>=PCM_PAGE ? PCM_PAGE :
            (u32)(max_bytes&~(unsigned long long)(ALIGNMENT-1u));
        if (cap_bytes<ALIGNMENT) return 0;
        max_pairs=(cap_bytes-64u)/4u;
    }
    const long long base=(long long)first*PCM_PAIRS,limit=(long long)end*PCM_PAIRS;
    const u32 now=tick();
    for (u32 back=valid-1u;back;--back) {
        const u32 slot=(head+4u-back)%4u,entry=PCM_RING+slot*24u;
        const u32 stamp=WORD(entry+16u),addr=WORD(entry),bytes=WORD(entry+4u);
        if (now-stamp>1600u) continue;
        if (!pcm_span(addr,bytes)) continue;
        const u32 pairs=bytes/4u;
        long long origin=(long long)(int)(stamp-clip.first_tick)*48;
        if (pcm.pairs) {
            const int elapsed=(int)(stamp-pcm.stamp);
            if (elapsed<0) continue;
            if (!elapsed) {
                if (slot!=pcm.slot || pairs!=pcm.pairs) continue;
                origin=pcm.origin;
            } else {
                const int drift=elapsed-(int)(pcm.pairs/48u);
                if (slot==(pcm.slot+1u)%4u && drift>=-8 && drift<=8)
                    origin=pcm.origin+pcm.pairs;
            }
        }
        const long long start=origin>pcm.next ? origin : pcm.next;
        if (origin+pairs<=start) continue;
        if (start>=limit) return 0;
        if (!finishing && origin+pairs>limit) return 0;
        long long stop=origin+pairs<limit ? origin+pairs : limit;
        u32 count=(u32)(stop-start);
        if (count>max_pairs) {
            count=max_pairs;
            stop=start+count;
        }
        if (!count) return 0;
        const u32 skip=(u32)(start-origin);
        const u32 used=64u+4u*count,span=(used+ALIGNMENT-1u)&~(ALIGNMENT-1u);
        CALL(0x10360facu,void,void *,const void *,u32)(page+16,(const void *)(addr+4u*skip),4u*count);
        pcm.next=stop;
        pcm.origin=origin;
        pcm.stamp=stamp;
        pcm.slot=slot;
        pcm.pairs=pairs;
        page[0]=0x31414c4eu; page[1]=span;
        page[2]=(u32)(start-base); page[3]=count;
        page[4]=48000; page[5]=2; page[6]=16; page[7]=(u32)((start-base)>>32);
        return span;
    }
    return 0;
}

static int service_pcm(int finishing)
{
    for (u32 pass=0;pass<2u;++pass) {
        const int previous=tail.fd>=0;
        struct part *part=previous ? &tail : &current;
        const u32 end=previous ? current.first : clip.frames;
        if (pcm.spill && !previous && pcm.next>=(long long)part->first*PCM_PAIRS) pcm.spill=0;
        if (!pcm.spill && pcm.next<(long long)part->first*PCM_PAIRS)
            pcm.next=(long long)part->first*PCM_PAIRS;
        const unsigned long long room=file_cap ?
            (file_cap>part->bytes ? file_cap-part->bytes : 0ull) : (unsigned long long)PCM_PAGE;
        int full=file_cap && room<ALIGNMENT;
        if (!full && (pcm.mode==1u || pcm.mode==2u) && (int)WORD(PCM_MUTEX)>0 &&
            CALL(0x10360f2fu,int,u32,u32)(PCM_MUTEX,0u)) {
            u32 *page=(u32 *)((u32)frame.data+PCM_OFFSET);
            const u32 span=read_pcm(page,part->first,end,previous || finishing,room);
            CALL(0x10360f13u,void,u32)(PCM_MUTEX);
            if (span) {
                const u32 used=64u+4u*page[3];
                for (u32 i=8;i<16;++i) page[i]=0;
                CALL(0x10361035u,void,void *,u32)((unsigned char *)page+used,span-used);
                cache_blocks((u32)page,span,1);
                if (!append_block(part,page,span)) return 0;
                full=file_cap && (part->bytes>=file_cap || file_cap-part->bytes<ALIGNMENT);
            }
        }
        if (previous) {
            if (pcm.next>=(long long)end*PCM_PAIRS || clip.frames-end>=NLC_FPS)
                return close_part(&tail);
            if (full) {
                if (!close_part(&tail)) return 0;
                pcm.spill=1;
                continue;
            }
        } else if (full && pcm.next<(long long)end*PCM_PAIRS) {
            if (!close_part(&current) || !open_part()) return 0;
            pcm.spill=1;
            continue;
        }
        break;
    }
    return 1;
}

static int finish_pcm(void)
{
    if (pcm.mode!=1u && pcm.mode!=2u) return 1;
    const u32 start=tick();
    while (pcm.next<(long long)clip.frames*PCM_PAIRS) {
        if (!service_pcm(1)) return 0;
        if (pcm.next>=(long long)clip.frames*PCM_PAIRS || tick()-start>=650u) break;
        sleep_ms(2);
    }
    return 1;
}
