/* SPDX-License-Identifier: MIT */

enum { OG_BAND_EDGE=1158u, OG_BAND_BLOCK_ROWS=64u, OG_BAND_LIMIT_US=16000u };
static const unsigned short og_band_weights[]={24,50,92,151,202,239,256};
static u8 og_band_lut[sizeof(og_band_weights)/sizeof(og_band_weights[0])][256];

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
    for (u32 row=0;row<sizeof(og_band_weights)/sizeof(og_band_weights[0]);++row)
        for (u32 y=0;y<256u;++y)
            og_band_lut[row][y]=(u8)(y+(((corrected[y]-y)*og_band_weights[row]+128u)>>8));
}

/* Run after raster DMA and before either consumer takes the slot. */
static int og_band_correct(u32 y)
{
    const u32 started=clock_us();
    const u32 last=sizeof(og_band_lut)/sizeof(og_band_lut[0])-1u;
    u32 row=OG_BAND_EDGE;
    while (row<MIPU_HEIGHT) {
        const u32 left=MIPU_HEIGHT-row, count=left<OG_BAND_BLOCK_ROWS ? left : OG_BAND_BLOCK_ROWS;
        const u32 address=y+row*NATIVE_2K_PITCH, bytes=count*NATIVE_2K_PITCH;
        CALL(0x1034fa29u,void,u32,u32)(address,bytes);
        for (const u32 end=row+count;row<end;++row) {
            const u32 offset=row-OG_BAND_EDGE;
            const u8 *lut=og_band_lut[offset<last ? offset : last];
            u32 *line=(u32 *)(y+row*NATIVE_2K_PITCH);
            for (u32 x=0;x<MIPU_WIDTH/4u;++x) {
                const u32 pixels=line[x];
                line[x]=lut[pixels&255u]|((u32)lut[(pixels>>8)&255u]<<8)|
                    ((u32)lut[(pixels>>16)&255u]<<16)|((u32)lut[pixels>>24]<<24);
            }
            u8 *tail=(u8 *)(line+MIPU_WIDTH/4u);
            for (u32 x=0;x<MIPU_WIDTH%4u;++x) tail[x]=lut[tail[x]];
        }
        CALL(0x1034f9edu,void,u32,u32)(address,bytes);
        if (clock_us()-started>=OG_BAND_LIMIT_US) break;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return row==MIPU_HEIGHT;
}
