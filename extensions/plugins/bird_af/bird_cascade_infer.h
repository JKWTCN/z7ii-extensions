/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_CASCADE_INFER_H
#define Z72_BIRD_CASCADE_INFER_H

enum { BIRD_FRAME_W=384, BIRD_FRAME_H=256, BIRD_BODY_W=BIRD_FRAME_W/8,
       BIRD_BODY_H=BIRD_FRAME_H/8, BIRD_HEAD_CROP=64, BIRD_HEAD_GRID=BIRD_HEAD_CROP/4,
       BIRD_BODY_CELLS=BIRD_BODY_W*BIRD_BODY_H, BIRD_MID_CELLS=BIRD_BODY_CELLS/4,
       BIRD_DEEP_CELLS=BIRD_MID_CELLS/4 };
static _Alignas(4) int16_t bird_cascade_fine[BIRD_BODY_CELLS*8];
static _Alignas(4) int16_t bird_cascade_mid[BIRD_MID_CELLS*16];
static _Alignas(4) int16_t bird_cascade_deep[BIRD_DEEP_CELLS*48];
static _Alignas(4) int16_t bird_cascade_scratch[BIRD_BODY_CELLS*8];
static _Alignas(4) int16_t bird_cascade_output[BIRD_BODY_CELLS*8];

static inline unsigned bird_cascade_extent(int log_size)
{
    /* Full-frame side length, 8*exp(log_size/512), sampled every 128 units. */
    static const uint16_t size[]={1,1,2,2,3,4,5,6,8,10,13,17,22,28,36,46,59,76,97,125,161,206,265,340,437};
    unsigned at=(unsigned)bird_fixed_clamp(log_size+1024,0,3072);
    unsigned i=at>>7,r=at&127u;
    return r ? (size[i]*(128u-r)+size[i+1u]*r+64u)>>7 : size[i];
}

static void bird_fixed_conv_rows(const int16_t *src,int16_t *dst,unsigned width,unsigned height,
                                 const struct bird_fixed_layer *layer,int relu,unsigned first,unsigned end)
{
    unsigned in=layer->in,out=layer->out,step=layer->stride,shift=layer->weight_shift;
    unsigned ow=width>>(step-1),columns=(in+3u)&~3u;
    int round=1<<(shift-1u);
    if (!layer->depthwise) {
        unsigned complete=out&~3u;
        for (unsigned i=first*ow;i<end*ow;++i) {
            const int16_t *pixel=src+i*columns;
            int16_t *output=dst+i*out;
            for (unsigned c=0;c<complete;c+=4) {
                const int32_t *bias=layer->bias+c;
                int sums[4]={bias[0],bias[1],bias[2],bias[3]};
                bird_dot4(pixel,layer->weights+c*columns,columns/4,sums);
                output[c]=bird_fixed_activation((sums[0]+round)>>shift,relu);
                output[c+1]=bird_fixed_activation((sums[1]+round)>>shift,relu);
                output[c+2]=bird_fixed_activation((sums[2]+round)>>shift,relu);
                output[c+3]=bird_fixed_activation((sums[3]+round)>>shift,relu);
            }
            /* Only the local heatmap has a fifth, unpaired output. */
            if (complete!=out) {
                int sum=layer->bias[complete];
                const int16_t *taps=layer->weights+complete*columns;
                for (unsigned j=0;j<columns;j+=2,taps+=8) {
#if defined(__arm__)
                    bird_word a=*(const bird_word *)(pixel+j),b=*(const bird_word *)taps;
                    __asm__("smlad %0, %1, %2, %0" : "+r"(sum) : "r"(a),"r"(b));
#else
                    sum+=pixel[j]*taps[0]+pixel[j+1]*taps[1];
#endif
                }
                output[complete]=bird_fixed_activation((sum+round)>>shift,relu);
            }
        }
        return;
    }
    static const int16_t zero[48];
    for (unsigned y=first;y<end;++y) for (unsigned x=0;x<ow;++x) {
        unsigned sy=y*step,sx=x*step;
        const int16_t *p[9];
        for (int dy=-1;dy<=1;++dy) for (int dx=-1;dx<=1;++dx) {
            unsigned yy=sy+dy,xx=sx+dx;
            p[3*(dy+1)+dx+1]=yy<height && xx<width ? src+(yy*width+xx)*in : zero;
        }
        int16_t *output=dst+(y*ow+x)*out;
        for (unsigned c=0;c<in;++c) {
            int sum=layer->bias[c];
#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
            for (unsigned tap=0;tap<9;++tap) sum+=p[tap][c]*layer->weights[tap*in+c];
            output[c]=bird_fixed_activation((sum+round)>>shift,1);
        }
    }
}

static void bird_fixed_conv(const int16_t *src,int16_t *dst,unsigned w,unsigned h,
                            const struct bird_fixed_layer *layer,int relu);

static void bird_cascade_block(const int16_t *src,int16_t *dst,unsigned w,unsigned h,
                               const struct bird_fixed_layer *layer)
{
    bird_fixed_conv(src,bird_cascade_scratch,w,h,layer,1);
    unsigned shift=layer->stride-1u;
    bird_fixed_conv(bird_cascade_scratch,dst,w>>shift,h>>shift,layer+1,1);
}

static void bird_cascade_upadd(int16_t *dest,const int16_t *src,unsigned w,unsigned h,unsigned c)
{
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const int16_t *p=src+((y/2)*(w/2)+x/2)*c;
        int16_t *q=dest+(y*w+x)*c;
        for (unsigned channel=0;channel<c;++channel)
            q[channel]=bird_fixed_activation(q[channel]+p[channel],1);
    }
}

#if defined(__arm__)
/* The full-frame input starts on a 64-byte boundary and uses 8-pixel cells.
 * SAD against zero sums four bytes, and GE/SEL computes lane-wise extrema. */
static unsigned bird_byte_reduce(bird_word value,int maximum)
{
    unsigned result=value&255u;
    for (unsigned shift=8;shift<32;shift+=8) {
        unsigned byte=(value>>shift)&255u;
        result=maximum ? (byte>result ? byte : result) : (byte<result ? byte : result);
    }
    return result;
}

static void bird_cascade_full_input(const unsigned char *frame,unsigned w,unsigned h)
{
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const unsigned char *p=frame+(8*y)*BIRD_FRAME_W+8*x;
        int16_t *output=bird_cascade_scratch+(y*w+x)*8;
        bird_word lo=0xffffffffu,hi=0;
        for (unsigned i=0;i<4;++i) {
            const unsigned char *q=p+(i/2)*4u*BIRD_FRAME_W+4u*(i%2);
            unsigned total=0;
            for (unsigned yy=0;yy<4;++yy) {
                bird_word v=*(const bird_word *)(q+yy*BIRD_FRAME_W),scratch;
                __asm__("usada8 %[total], %[value], %[zero], %[total]\n\t"
                        "usub8 %[tmp], %[value], %[lo]\n\t"
                        "sel %[lo], %[lo], %[value]\n\t"
                        "usub8 %[tmp], %[value], %[hi]\n\t"
                        "sel %[hi], %[value], %[hi]"
                        : [total] "+&r"(total), [lo] "+&r"(lo), [hi] "+&r"(hi), [tmp] "=&r"(scratch)
                        : [value] "r"(v), [zero] "r"(0u) : "cc");
            }
            output[i]=(int)(total>>2)-512;
        }
        output[4]=4*(bird_byte_reduce(hi,1)-bird_byte_reduce(lo,0));
        output[5]=output[6]=output[7]=0;
    }
}
#endif

static void bird_cascade_input(const unsigned char *frame,unsigned ox,unsigned oy,unsigned sample,
                               unsigned w,unsigned h,unsigned stride)
{
#if defined(__arm__)
    if (stride==8 && ox==0 && oy==0 && sample==1 && !((uintptr_t)frame&3u)) {
        bird_cascade_full_input(frame,w,h);
        return;
    }
#endif
    unsigned half=stride/2,dx=sample*half,dy=BIRD_FRAME_W*dx;
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const unsigned char *p=frame+(oy+y*sample*stride)*BIRD_FRAME_W+ox+x*sample*stride;
        unsigned low=255,high=0;
        int16_t *output=bird_cascade_scratch+(y*w+x)*8;
        for (unsigned i=0;i<4;++i) {
            const unsigned char *q=p+(i/2)*dy+(i%2)*dx;
            unsigned sum=0;
            for (unsigned yy=0;yy<half;++yy) for (unsigned xx=0;xx<half;++xx) {
                unsigned pixel=q[yy*sample*BIRD_FRAME_W+xx*sample];
                sum+=pixel;
                if (pixel<low) low=pixel;
                if (pixel>high) high=pixel;
            }
            output[i]=(int)(stride==8 ? sum>>2 : sum)-512;
        }
        output[4]=4*(high-low);
        output[5]=output[6]=output[7]=0;
    }
}

static void bird_cascade_forward(unsigned w,unsigned h,const struct bird_fixed_layer *layers)
{
    unsigned mw=w/2,mh=h/2,dw=w/4,dh=h/4;
    bird_fixed_conv(bird_cascade_scratch,bird_cascade_output,w,h,layers,1);
    bird_cascade_block(bird_cascade_output,bird_cascade_fine,w,h,layers+1);
    bird_cascade_block(bird_cascade_fine,bird_cascade_mid,w,h,layers+3);
    bird_cascade_block(bird_cascade_mid,bird_cascade_deep,mw,mh,layers+5);
    bird_cascade_block(bird_cascade_deep,bird_cascade_output,dw,dh,layers+7);
    bird_cascade_block(bird_cascade_output,bird_cascade_deep,dw,dh,layers+9);
    bird_cascade_block(bird_cascade_deep,bird_cascade_output,dw,dh,layers+11);
    bird_fixed_conv(bird_cascade_output,bird_cascade_scratch,dw,dh,layers+13,1);
    bird_cascade_upadd(bird_cascade_mid,bird_cascade_scratch,mw,mh,16);
    bird_fixed_conv(bird_cascade_mid,bird_cascade_scratch,mw,mh,layers+14,1);
    bird_cascade_upadd(bird_cascade_fine,bird_cascade_scratch,w,h,layers[14].out);
    bird_fixed_conv(bird_cascade_fine,bird_cascade_output,w,h,layers+15,0);
}

#endif
