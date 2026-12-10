/* SPDX-License-Identifier: MIT */

enum {
    OG_BAND_EDGE=1158u, OG_BAND_BLOCK_ROWS=64u, OG_BAND_LIMIT_US=16000u,
    OG_BAND_DEFAULT_GAIN=32u, OG_BAND_MAX_GAIN=64u,
    OG_BAND_GROUPS=8u, OG_BAND_GROUP_WIDTH=256u, OG_BAND_POINTS=16u
};
static const unsigned short og_band_weights[]={24,50,92,151,202,239,256};
static u8 og_band_lut[OG_BAND_MAX_GAIN+1u][256];
static _Alignas(64) unsigned short og_band_pairs[4096];
static u32 og_band_pairs_gain;
static int og_band_gain_filtered,og_band_cb_filtered,og_band_cr_filtered;

static void og_band_build_lut(void)
{
    /* Visible luma pairs measured on opposite sides of the seam in
     * DSC_2201, DSC_2204 and DSC_2206. Interpolate to black and white. */
    static const u8 corrected[256]={
          0,  1,  3,  4,  6,  7,  8, 10, 11, 12, 14, 15, 17, 18, 19, 21,
         22, 23, 24, 26, 27, 28, 30, 31, 32, 33, 35, 36, 37, 38, 39, 41,
         42, 43, 44, 45, 46, 48, 49, 50, 51, 53, 54, 55, 56, 58, 59, 60,
         61, 63, 64, 65, 66, 67, 68, 69, 71, 72, 73, 74, 75, 76, 77, 78,
         79, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95,
         96, 97, 98, 99,101,102,103,104,105,106,107,108,109,111,112,113,
        114,115,116,118,119,120,121,123,124,125,126,128,129,130,131,133,
        134,135,136,137,138,139,140,141,142,143,144,145,146,147,148,148,
        149,150,151,152,153,153,154,155,156,157,158,159,160,161,162,163,
        164,165,166,167,168,169,170,171,172,173,174,175,176,177,178,179,
        180,181,182,183,184,184,185,186,187,187,188,189,190,191,191,192,
        193,194,195,195,196,197,198,198,199,200,201,202,202,203,204,205,
        206,206,207,208,209,209,210,211,212,213,213,214,215,216,217,217,
        218,219,220,220,221,222,223,224,224,225,226,227,228,228,229,230,
        231,231,232,233,234,235,235,236,237,238,239,239,240,241,242,242,
        243,244,245,246,246,247,248,249,250,250,251,252,253,253,254,255,
    };
    for (int gain=0;gain<=OG_BAND_MAX_GAIN;++gain) {
        int previous=0;
        for (int y=0;y<256;++y) {
            const int value=y+((corrected[y]-y)*gain+16)/32;
            previous=value>255 ? 255 : value<previous ? previous : value;
            og_band_lut[gain][y]=(u8)previous;
        }
    }
}

static int og_band_abs(int value)
{
    return value<0 ? -value : value;
}

static int og_band_median(int *values,u32 count,int fallback)
{
    if (count<OG_BAND_GROUPS/2u) return fallback;
    for (u32 i=1;i<count;++i) {
        const int value=values[i];
        u32 j=i;
        while (j && values[j-1u]>value) {
            values[j]=values[j-1u];
            --j;
        }
        values[j]=value;
    }
    return (values[(count-1u)/2u]+values[count/2u])/2;
}

static int og_band_round(int value,u32 shift)
{
    const int half=1<<(shift-1u);
    return value<0 ? -((-value+half)>>shift) : (value+half)>>shift;
}

/* Extrapolate the local slope to the center of the seam from both sides. */
static void og_band_measure(u32 y,u32 uv,int strength[3])
{
    static const unsigned short sample_rows[]={1150u,1156u,1168u,1174u};
    short sums[4][OG_BAND_GROUPS][3]={0};
    for (u32 i=0;i<4u;++i) {
        const u32 luma=y+sample_rows[i]*NATIVE_2K_PITCH;
        const u32 chroma=uv+sample_rows[i]/2u*NATIVE_2K_PITCH;
        CALL(0x1034fa29u,void,u32,u32)(luma,NATIVE_2K_PITCH);
        CALL(0x1034fa29u,void,u32,u32)(chroma,NATIVE_2K_PITCH);
        for (u32 group=0;group<OG_BAND_GROUPS;++group)
            for (u32 col=0;col<OG_BAND_POINTS;++col) {
                const u32 x=8u+group*OG_BAND_GROUP_WIDTH+col*(OG_BAND_GROUP_WIDTH/OG_BAND_POINTS);
                sums[i][group][0]+=BYTE(luma+x);
                sums[i][group][1]+=BYTE(chroma+x);
                sums[i][group][2]+=BYTE(chroma+x+1u);
            }
    }

    int candidates[3][OG_BAND_GROUPS];
    u32 counts[3]={0};
    for (u32 group=0;group<OG_BAND_GROUPS;++group)
        for (u32 channel=0;channel<3u;++channel) {
            const int a=sums[0][group][channel],b=sums[1][group][channel];
            const int c=sums[2][group][channel],d=sums[3][group][channel];
            const int slope_limit=(channel ? 3 : 5)*(int)OG_BAND_POINTS;
            if (og_band_abs(b-a)>slope_limit || og_band_abs(d-c)>slope_limit) continue;
            const int below=2*c-d, delta=2*b-a-below;
            if (channel) {
                if (og_band_abs(delta)<=9*(int)OG_BAND_POINTS)
                    candidates[channel][counts[channel]++]=delta;
            } else {
                const int level=(below+8)>>4;
                if (level<12 || level>230 || delta< -4*(int)OG_BAND_POINTS ||
                    delta>32*(int)OG_BAND_POINTS) continue;
                const int curve=(og_band_lut[OG_BAND_DEFAULT_GAIN][level]-level)*(int)OG_BAND_POINTS;
                if (curve<=0) continue;
                const u32 scaled=delta>0 ? (u32)(delta*OG_BAND_DEFAULT_GAIN+curve/2) : 0u;
                u32 gain;
                __asm__(".arch_extension idiv\n\tudiv %0,%1,%2" : "=r"(gain) : "r"(scaled),"r"(curve));
                candidates[0][counts[0]++]=gain>OG_BAND_MAX_GAIN ? OG_BAND_MAX_GAIN : (int)gain;
            }
        }
    strength[0]=og_band_median(candidates[0],counts[0],OG_BAND_DEFAULT_GAIN);
    for (u32 channel=1;channel<3u;++channel) {
        const int median=og_band_median(candidates[channel],counts[channel],0);
        const int limit=6*(int)OG_BAND_POINTS;
        strength[channel]=median>limit ? limit : median< -limit ? -limit : median;
    }
}

static void og_band_correct_uv(u32 uv,int cb,int cr)
{
    const u32 first=OG_BAND_EDGE/2u,rows=MIPU_HEIGHT/2u-first;
    const u32 address=uv+first*NATIVE_2K_PITCH,bytes=rows*NATIVE_2K_PITCH;
    CALL(0x1034fa29u,void,u32,u32)(address,bytes);
    for (u32 row=0;row<rows;++row) {
        static const int chroma_weights[]={1,4,7,8};
        const int weight=chroma_weights[row<3u ? row : 3u];
        const int u=og_band_round(cb*weight,3u),v=og_band_round(cr*weight,3u);
        if (!u && !v) continue;
        u32 add=(u>0 ? (u32)u : 0u)|((v>0 ? (u32)v : 0u)<<8);
        u32 sub=(u<0 ? (u32)-u : 0u)|((v<0 ? (u32)-v : 0u)<<8);
        add|=add<<16;
        sub|=sub<<16;
        u32 *const line=(u32 *)(address+row*NATIVE_2K_PITCH);
        u32 *next=line;
        const u32 *const end=line+MIPU_WIDTH/16u*4u;
        /* ARMv7 byte saturation on four words per load/store. */
        __asm__ volatile(
            "1: ldmia %[next], {r4-r7}\n\t"
            "uqadd8 r4,r4,%[add]\n\tuqsub8 r4,r4,%[sub]\n\t"
            "uqadd8 r5,r5,%[add]\n\tuqsub8 r5,r5,%[sub]\n\t"
            "uqadd8 r6,r6,%[add]\n\tuqsub8 r6,r6,%[sub]\n\t"
            "uqadd8 r7,r7,%[add]\n\tuqsub8 r7,r7,%[sub]\n\t"
            "stmia %[next]!, {r4-r7}\n\t"
            "cmp %[next], %[end]\n\tbne 1b"
            : [next] "+&r"(next)
            : [end] "r"(end), [add] "r"(add), [sub] "r"(sub)
            : "r4","r5","r6","r7","cc","memory");
        for (;next<line+MIPU_WIDTH/4u;++next) {
            u32 pixel=*next;
            __asm__("uqadd8 %0,%0,%1\n\tuqsub8 %0,%0,%2" : "+&r"(pixel) : "r"(add),"r"(sub));
            *next=pixel;
        }
        u32 tail=HALF((u32)next);
        __asm__("uqadd8 %0,%0,%1\n\tuqsub8 %0,%0,%2" : "+&r"(tail) : "r"(add),"r"(sub));
        HALF((u32)next)=(unsigned short)tail;
    }
    CALL(0x1034f9edu,void,u32,u32)(address,bytes);
}

static u32 og_band_pairs_match(u32 pixels)
{
    return !((pixels^(pixels>>8))&0x00f000f0u);
}

static int og_band_use_pairs(u32 address,u32 count,u32 gain)
{
    /* Sample both ends of this cache block. Use the byte table on detailed
     * rows where most adjacent samples would miss the paired lookup. */
    u32 matches=0;
    for (u32 x=0;x<MIPU_WIDTH/4u;x+=16u) {
        matches+=og_band_pairs_match(WORD(address+4u*x));
        matches+=og_band_pairs_match(WORD(address+(count-1u)*NATIVE_2K_PITCH+4u*x));
    }
    enum { SAMPLES=2u*((MIPU_WIDTH/4u+15u)/16u) };
    if (matches<SAMPLES*4u/5u) return 0;
    if (og_band_pairs_gain!=gain) {
        const u8 *const lut=og_band_lut[gain];
        /* The index holds the first byte and the second byte's low nibble.
         * Both bytes share the high nibble of the first byte. */
        for (u32 second=0;second<16u;++second)
            for (u32 first=0;first<256u;++first)
                og_band_pairs[(second<<8)|first]=(unsigned short)
                    (lut[first]|((u32)lut[(first&0xf0u)|second]<<8));
        og_band_pairs_gain=gain;
    }
    return 1;
}

static inline u32 og_band_luma_word(const u8 *lut,u32 pixels)
{
    return lut[pixels&255u]|((u32)lut[(pixels>>8)&255u]<<8)|
           ((u32)lut[(pixels>>16)&255u]<<16)|((u32)lut[pixels>>24]<<24);
}

static void og_band_luma_pairs(u32 *line,const u8 *lut)
{
    const u32 *const end=line+MIPU_WIDTH/4u;
    u32 pixel,lo,hi;
    /* Keep the two table addresses in registers across the scanline. */
    __asm__ volatile(
        "1: ldr %[pixel], [%[line]]\n\t"
        "eor %[lo], %[pixel], %[pixel], lsr #8\n\t"
        "tst %[lo], #0x00f000f0\n\tbne 3f\n\t"
        "ubfx %[hi], %[pixel], #16, #12\n\t"
        "ubfx %[lo], %[pixel], #0, #12\n\t"
        "ldrh %[lo], [%[pairs], %[lo], lsl #1]\n\t"
        "ldrh %[hi], [%[pairs], %[hi], lsl #1]\n\t"
        "orr %[pixel], %[lo], %[hi], lsl #16\n"
        "2: str %[pixel], [%[line]], #4\n\t"
        "cmp %[line], %[end]\n\tblo 1b\n\tb 4f\n"
        "3: uxtb %[lo], %[pixel]\n\t"
        "uxtb %[hi], %[pixel], ror #8\n\t"
        "ldrb %[lo], [%[lut], %[lo]]\n\t"
        "ldrb %[hi], [%[lut], %[hi]]\n\t"
        "orr %[lo], %[lo], %[hi], lsl #8\n\t"
        "uxtb %[hi], %[pixel], ror #16\n\t"
        "ldrb %[hi], [%[lut], %[hi]]\n\t"
        "orr %[lo], %[lo], %[hi], lsl #16\n\t"
        "lsr %[hi], %[pixel], #24\n\t"
        "ldrb %[hi], [%[lut], %[hi]]\n\t"
        "orr %[pixel], %[lo], %[hi], lsl #24\n\tb 2b\n"
        "4:"
        : [line] "+&r"(line), [pixel] "=&r"(pixel), [lo] "=&r"(lo), [hi] "=&r"(hi)
        : [end] "r"(end), [pairs] "r"(og_band_pairs), [lut] "r"(lut)
        : "cc","memory");
}

/* Run after raster DMA and before either consumer takes the slot. */
static int og_band_correct(u32 y)
{
    const u32 started=clock_us(),uv=y+NATIVE_2K_UV;
    int strength[3];
    og_band_measure(y,uv,strength);
    if (og_band_gain_filtered<0) {
        og_band_gain_filtered=8*strength[0];
        og_band_cb_filtered=strength[1];
        og_band_cr_filtered=strength[2];
    } else {
        og_band_gain_filtered=(3*og_band_gain_filtered+8*strength[0]+2)/4;
        og_band_cb_filtered=og_band_round(3*og_band_cb_filtered+strength[1],2u);
        og_band_cr_filtered=og_band_round(3*og_band_cr_filtered+strength[2],2u);
    }
    const u32 gain=(u32)(og_band_gain_filtered+4)/8u;
    const u32 last=sizeof(og_band_weights)/sizeof(og_band_weights[0])-1u;
    u32 row=OG_BAND_EDGE, elapsed=0;
    while (gain && row<MIPU_HEIGHT) {
        const u32 left=MIPU_HEIGHT-row, count=left<OG_BAND_BLOCK_ROWS ? left : OG_BAND_BLOCK_ROWS;
        const u32 address=y+row*NATIVE_2K_PITCH, bytes=count*NATIVE_2K_PITCH;
        CALL(0x1034fa29u,void,u32,u32)(address,bytes);
        const int paired=og_band_use_pairs(address,count,gain);
        for (const u32 end=row+count;row<end;++row) {
            const u32 offset=row-OG_BAND_EDGE;
            const u32 scale=(og_band_weights[offset<last ? offset : last]*gain+128u)>>8;
            const u8 *const lut=og_band_lut[scale];
            u32 *line=(u32 *)(y+row*NATIVE_2K_PITCH);
            if (paired && scale==gain) {
                og_band_luma_pairs(line,lut);
            } else {
                for (u32 x=0;x<MIPU_WIDTH/4u;++x) line[x]=og_band_luma_word(lut,line[x]);
            }
            u8 *tail=(u8 *)(line+MIPU_WIDTH/4u);
            for (u32 x=0;x<MIPU_WIDTH%4u;++x) tail[x]=lut[tail[x]];
        }
        CALL(0x1034f9edu,void,u32,u32)(address,bytes);
        elapsed=clock_us()-started;
        if (elapsed>=OG_BAND_LIMIT_US) break;
    }
    int cb=0,cr=0;
    if ((!gain || row==MIPU_HEIGHT) && clock_us()-started<OG_BAND_LIMIT_US-3000u) {
        cb=og_band_round(og_band_cb_filtered,4u);
        cr=og_band_round(og_band_cr_filtered,4u);
        if (cb || cr) og_band_correct_uv(uv,cb,cr);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    elapsed=clock_us()-started;
    store(&og_record_trace[OG_REC_BAND_GAIN],gain);
    store(&og_record_trace[OG_REC_BAND_CB],128+cb);
    store(&og_record_trace[OG_REC_BAND_CR],128+cr);
    if (elapsed>load(&og_record_trace[OG_REC_BAND_MAX_US])) store(&og_record_trace[OG_REC_BAND_MAX_US],elapsed);
    return !gain || row==MIPU_HEIGHT;
}
