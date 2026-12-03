/* SPDX-License-Identifier: MIT */
#ifndef Z72_BA2_CUB_HEATMAP_H
#define Z72_BA2_CUB_HEATMAP_H

#include "ba2_cub_eye.h"
#include "ba2_cub_heat_weights.h"
#include "ba2_cub_near_weights.h"

enum {
    CUB_HEAT_CELL=8, CUB_HEAT_WIDTH=PITCH/CUB_HEAT_CELL, CUB_HEAT_HEIGHT=FRAME_BYTES/PITCH/CUB_HEAT_CELL,
    CUB_HEAT_PAD=4, CUB_HEAT_PITCH=CUB_HEAT_WIDTH+2*CUB_HEAT_PAD,
    CUB_HEAT_CELLS=CUB_HEAT_WIDTH*CUB_HEAT_HEIGHT,
    CUB_HEAT_PLANE=CUB_HEAT_PITCH*(CUB_HEAT_HEIGHT+2*CUB_HEAT_PAD)
};
static _Alignas(4) int16_t cub_heat_input[CUB_HEAT_PLANE][2];
static _Alignas(4) int16_t cub_heat_planes[2][CUB_HEAT_PLANE][CUB_NEAR_CHANNELS];
static int cub_heat_scores[CUB_HEAT_CELLS];

struct cub_heat_model {
    u32 channels,near,local_shift;
    int bias,threshold;
    const int *stem_bias,*spatial_bias,*mix_bias;
    const short *stem,*spatial,*mix,*output;
};

static const struct cub_heat_model cub_heat_models[]={
    {CUB_HEAT_CHANNELS,0,2,CUB_HEAT_OUTPUT_BIAS,CUB_HEAT_THRESHOLD,
     cub_heat_stem_bias,&cub_heat_spatial_bias[0][0],&cub_heat_mix_bias[0][0],
     &cub_heat_stem_weights[0][0],&cub_heat_spatial_weights[0][0][0],
     &cub_heat_mix_weights[0][0][0],cub_heat_output_weights},
    {CUB_NEAR_CHANNELS,1,6,CUB_NEAR_OUTPUT_BIAS,CUB_NEAR_THRESHOLD,
     cub_near_stem_bias,&cub_near_spatial_bias[0][0],&cub_near_mix_bias[0][0],
     &cub_near_stem_weights[0][0],&cub_near_spatial_weights[0][0][0],
     &cub_near_mix_weights[0][0][0],cub_near_output_weights}
};

/* Stem, first and second spatial layer, then the cells used by BA2. */
static uint64_t cub_heat_required[4][CUB_HEAT_HEIGHT];
_Static_assert(CUB_HEAT_WIDTH<64u,"Heatmap rows must fit a bit set");

static u32 cub_heat_next(uint64_t *bits)
{
    u32 low=(u32)*bits;
    u32 x=low ? (u32)__builtin_ctz(low) : 32u+(u32)__builtin_ctz((u32)(*bits>>32));
    *bits&=*bits-1u;
    return x;
}

static void cub_heat_dependencies(void)
{
    const uint64_t mask=((uint64_t)1u<<CUB_HEAT_WIDTH)-1u;
    for (u32 layer=3u;layer;--layer) {
        u32 dil=1u<<(layer-1u);
        const uint64_t *next=cub_heat_required[layer];
        for (u32 y=0;y<CUB_HEAT_HEIGHT;++y) {
            uint64_t needed=next[y];
            if (y>=dil) needed|=next[y-dil];
            if (y+dil<CUB_HEAT_HEIGHT) needed|=next[y+dil];
            cub_heat_required[layer-1u][y]=(needed|(needed<<dil)|(needed>>dil))&mask;
        }
    }
}

static u32 cub_heat_cell(u32 x,u32 y)
{
    return (y+CUB_HEAT_PAD)*CUB_HEAT_PITCH+x+CUB_HEAT_PAD;
}

static u32 cub_heat_reduce(const unsigned char *frame)
{
    u32 total=0;
    for (u32 y=0;y<CUB_HEAT_HEIGHT;++y) {
        for (u32 x=0;x<CUB_HEAT_WIDTH;++x) {
            const unsigned char *tile=frame+(y*PITCH+x)*CUB_HEAT_CELL;
            u32 sum=0,low=255,high=0;
            for (u32 j=0;j<CUB_HEAT_CELL;++j) {
                for (u32 i=0;i<CUB_HEAT_CELL;++i) {
                    u32 v=tile[j*PITCH+i];
                    sum+=v;
                    if (v<low) low=v;
                    if (v>high) high=v;
                }
            }
            int16_t *cell=cub_heat_input[cub_heat_cell(x,y)];
            cell[0]=sum/(CUB_HEAT_CELL*CUB_HEAT_CELL);
            cell[1]=(int)(high-low)-32;
            total+=cell[0];
        }
    }
    int mean=(int)(total/CUB_HEAT_CELLS);
    for (u32 y=0;y<CUB_HEAT_HEIGHT;++y)
        for (u32 x=0;x<CUB_HEAT_WIDTH;++x)
            cub_heat_input[cub_heat_cell(x,y)][0]-=mean;
    return (u32)mean;
}

static int16_t cub_heat_relu(int x)
{
    int value=(x+256)>>9;
    return value<0 ? 0 : (value>32767 ? 32767 : value);
}

static void cub_heat_stem(const struct cub_heat_model *model)
{
    _Alignas(4) int16_t features[52];
    features[50]=features[51]=0;
    for (u32 y=0;y<CUB_HEAT_HEIGHT;++y) {
        for (uint64_t bits=cub_heat_required[0][y];bits;) {
            u32 x=cub_heat_next(&bits);
            u32 index=cub_heat_cell(x,y);
            const int16_t (*top)[2]=cub_heat_input+index-2*CUB_HEAT_PITCH-2;
            for (u32 j=0;j<5u;++j)
                for (u32 i=0;i<5u;++i) {
                    features[2u*(j*5u+i)]=top[j*CUB_HEAT_PITCH+i][0];
                    features[2u*(j*5u+i)+1u]=top[j*CUB_HEAT_PITCH+i][1];
                }
            for (u32 c=0;c<model->channels;c+=4u) {
                const int *bias=model->stem_bias+c;
                int sums[]={bias[0],bias[1],bias[2],bias[3]};
                bird_dot4(features,model->stem+52u*c,13u,sums);
                for (u32 lane=0;lane<4u;++lane)
                    cub_heat_planes[0][index][c+lane]=cub_heat_relu(sums[lane]);
            }
        }
    }
}

static void cub_heat_layer(u32 layer,const struct cub_heat_model *model)
{
    int dil=1<<(int)layer;
    const int16_t (*src)[CUB_NEAR_CHANNELS]=cub_heat_planes[layer&1u];
    int16_t (*dst)[CUB_NEAR_CHANNELS]=cub_heat_planes[(layer+1u)&1u];
    for (u32 y=0;y<CUB_HEAT_HEIGHT;++y) {
        for (uint64_t bits=cub_heat_required[layer+1u][y];bits;) {
            u32 x=cub_heat_next(&bits);
            u32 index=cub_heat_cell(x,y);
            const int16_t *near[9];
            for (int j=0;j<3;++j)
                for (int i=0;i<3;++i)
                    near[j*3+i]=src[(int)index+(j-1)*dil*CUB_HEAT_PITCH+(i-1)*dil];
            _Alignas(4) int16_t features[CUB_NEAR_CHANNELS];
            for (u32 c=0;c<model->channels;++c) {
                int sum=model->spatial_bias[layer*model->channels+c];
#pragma clang loop unroll(full)
                for (u32 t=0;t<9u;++t)
                    sum+=near[t][c]*model->spatial[(9u*layer+t)*model->channels+c];
                features[c]=cub_heat_relu(sum);
            }
            for (u32 c=0;c<model->channels;c+=4u) {
                const int *bias=model->mix_bias+layer*model->channels+c;
                int sums[]={bias[0],bias[1],bias[2],bias[3]};
                bird_dot4(features,model->mix+(layer*model->channels+c)*model->channels,model->channels/4u,sums);
                for (u32 lane=0;lane<4u;++lane) dst[index][c+lane]=cub_heat_relu(sums[lane]);
            }
        }
    }
}

static u32 cub_heat_infer(const unsigned char *frame,const struct cub_heat_model *model)
{
    if (model->near) {
        uint64_t previous=0,current=cub_heat_required[3][0];
        const uint64_t mask=((uint64_t)1u<<CUB_HEAT_WIDTH)-1u;
        for (u32 y=0;y<CUB_HEAT_HEIGHT;++y) {
            uint64_t next=y+1u<CUB_HEAT_HEIGHT ? cub_heat_required[3][y+1u] : 0;
            uint64_t row=previous|current|next;
            cub_heat_required[3][y]=(row|(row<<1)|(row>>1))&mask;
            previous=current;
            current=next;
        }
    }
    cub_heat_dependencies();
    u32 mean=cub_heat_reduce(frame);
    cub_heat_stem(model);
    for (u32 layer=0;layer<3u;++layer) cub_heat_layer(layer,model);
    for (u32 y=0;y<CUB_HEAT_HEIGHT;++y) {
        for (uint64_t bits=cub_heat_required[3][y];bits;) {
            u32 x=cub_heat_next(&bits);
            const int16_t *last=cub_heat_planes[1][cub_heat_cell(x,y)];
            int sum=model->bias;
            for (u32 c=0;c<model->channels;++c) sum+=last[c]*model->output[c];
            cub_heat_scores[y*CUB_HEAT_WIDTH+x]=4*sum;
        }
    }
    return mean;
}

struct cub_heat_result { u32 position; int score; u32 candidates,scored,accepted,heat_ms,rank_ms; };
struct cub_heat_candidate { u32 position,cell; };
struct cub_heat_choice { struct cub_heat_candidate candidate; int prior; };
struct cub_heat_list {
    u32 count;
    struct cub_heat_choice rows[CUB_HEAT_SHORTLIST];
};

enum { CUB_HEAT_KEYS=2048 };
static u32 cub_heat_seen[CUB_HEAT_KEYS];
_Static_assert(CUB_HEAT_KEYS>2u*FEATURE_HIT_LIMIT,"Dual-gate positions must fit");

static struct cub_heat_candidate cub_heat_candidates[2u*FEATURE_HIT_LIMIT];

static int cub_heat_new(u32 position)
{
    u32 index=((position^(position>>11)^(position>>22))*0x9e3779b1u)>>21;
    while (cub_heat_seen[index]) {
        if (cub_heat_seen[index]==position) return 0;
        index=(index+1u)&(CUB_HEAT_KEYS-1u);
    }
    cub_heat_seen[index]=position;
    return 1;
}

static int cub_heat_above(u32 position,int prior,struct cub_heat_choice other)
{
    return cub_eye_better(prior,position,other.prior,other.candidate.position);
}

static void cub_heat_keep(struct cub_heat_list *list,u32 position,u32 cell,int prior)
{
    u32 count=list->count;
    if (count==CUB_HEAT_SHORTLIST && !cub_heat_above(position,prior,list->rows[count-1u])) return;
    u32 matches=0,last=0;
    for (u32 i=0;i<count;++i) {
        if (list->rows[i].candidate.cell==cell) {
            last=i;
            ++matches;
        }
    }
    if (matches==CUB_HEAT_PER_CELL) {
        if (!cub_heat_above(position,prior,list->rows[last])) return;
        --count;
        for (u32 i=last;i<count;++i) list->rows[i]=list->rows[i+1u];
    }
    u32 i=count;
    if (i==CUB_HEAT_SHORTLIST) --i;
    else ++count;
    for (;i && cub_heat_above(position,prior,list->rows[i-1u]);--i)
        list->rows[i]=list->rows[i-1u];
    list->rows[i]=(struct cub_heat_choice){{position,cell},prior};
    list->count=count;
}

static u32 cub_heat_window(u32 position,u32 *x,u32 *y,struct bird_crop crop)
{
    u32 scale=(position&63u)-CUB_EYE_FIRST_SCALE;
    if (scale>=sizeof(cub_eye_sizes)) return 0;
    u32 side=cub_eye_sizes[scale];
    u32 left=((position>>12)&1023u)+crop.x,top=(position>>22)+crop.y;
    if (left+side>PITCH || top+side>FRAME_BYTES/PITCH) return 0;
    *x=left+side/2u;
    *y=top+side/2u;
    return side;
}

static u32 cub_heat_collect(struct cub_heat_candidate *output,const unsigned char *hardware,u32 count,
                            const struct bird_roi *roi,struct bird_crop crop)
{
    enum { FIRST_SCORE=586u, STEP=22u, TAIL_MAX=7u };
    u32 candidates=0;
    for (u32 i=0;i<count;++i) {
        u32 word=WORD(hardware+i*HARDWARE_RECORD_BYTES);
        u32 raw=word&0x3fffffu;
        if (((word>>24)&31u)!=13u || raw+STEP/2u<FIRST_SCORE) continue;
        u32 code=(raw+STEP/2u-FIRST_SCORE)/STEP;
        int pulse=(int)raw-(int)(FIRST_SCORE+code*STEP)+(int)TAIL_MAX;
        if (code>=64u || pulse<0 || pulse>2*(int)TAIL_MAX || (pulse&1)) continue;
        u32 pos=WORD(hardware+i*HARDWARE_RECORD_BYTES+4u),x,y;
        if (!cub_heat_window(pos,&x,&y,crop) || !bird_roi_contains(roi,x,y) || !cub_heat_new(pos)) continue;
        u32 row=y/CUB_HEAT_CELL,col=x/CUB_HEAT_CELL;
        output[candidates++]=(struct cub_heat_candidate){pos,row*CUB_HEAT_WIDTH+col};
        cub_heat_required[3][row]|=(uint64_t)1u<<col;
    }
    return candidates;
}

static int cub_heat_prior(u32 x,u32 y)
{
    enum { GRID_DISTANCE=14, GRID_PENALTY=2500 };
    int col=x/CUB_HEAT_CELL,row=y/CUB_HEAT_CELL;
    int best=INT32_MIN;
    for (int dy=-1;dy<=1;++dy) {
        int iy=row+dy;
        if (iy<0 || (u32)iy>=CUB_HEAT_HEIGHT) continue;
        for (int dx=-1;dx<=1;++dx) {
            int ix=col+dx;
            if (ix<0 || (u32)ix>=CUB_HEAT_WIDTH) continue;
            int ox=(int)x-(ix*(int)CUB_HEAT_CELL+4),oy=(int)y-(iy*(int)CUB_HEAT_CELL+4);
            int distance=(ox<0 ? -ox : ox)+(oy<0 ? -oy : oy);
            if (distance>GRID_DISTANCE) continue;
            int score=cub_heat_scores[iy*CUB_HEAT_WIDTH+ix]-GRID_PENALTY*distance;
            if (score>best) best=score;
        }
    }
    return best;
}

static u32 cub_heat_prepare_list(const unsigned char *frame,struct bird_crop crop,u32 count,struct cub_heat_list *list,
                                 const struct cub_heat_model *model)
{
    u32 mean=cub_heat_infer(frame,model);
    for (u32 i=0;i<count;++i) {
        const struct cub_heat_candidate *candidate=&cub_heat_candidates[i];
        u32 x,y;
        if (cub_heat_window(candidate->position,&x,&y,crop))
            cub_heat_keep(list,candidate->position,candidate->cell,
                          model->near ? cub_heat_prior(x,y) : cub_heat_scores[candidate->cell]);
    }
    return mean;
}

static void cub_heat_rank(const unsigned char *frame,const struct cub_heat_list *list,struct cub_heat_result *result,struct bird_crop crop,
                          const struct cub_heat_model *model)
{
    for (u32 i=0;i<list->count;++i) {
        struct cub_heat_choice choice=list->rows[i];
        struct cub_heat_candidate candidate=choice.candidate;
        u32 x,y,side=cub_heat_window(candidate.position,&x,&y,crop);
        int score=choice.prior+(cub_eye_score(frame,x,y,side,0)>>model->local_shift);
        if (!result->scored || cub_eye_better(score,candidate.position,result->score,result->position)) {
            result->position=candidate.position;
            result->score=score;
        }
        ++result->scored;
    }
    result->accepted=result->scored && result->score>model->threshold;
}

#endif
