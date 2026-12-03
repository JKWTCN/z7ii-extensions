/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_EYE_REFINE_H
#define Z72_BIRD_EYE_REFINE_H

enum { EYE_REFINE_RADIUS=12, EYE_REFINE_BORDER=10, EYE_CONTRAST_MIN=48,
       EYE_SUM_SIZE=2*(EYE_REFINE_RADIUS+EYE_REFINE_BORDER)+2 };
static u32 eye_sum[EYE_SUM_SIZE][EYE_SUM_SIZE];

static inline int eye_patch_mean(u32 x,u32 y,u32 half,u32 count)
{
    u32 left=x-half,top=y-half,right=x+half+1u,bottom=y+half+1u;
    u32 sum=eye_sum[bottom][right]-eye_sum[top][right]-eye_sum[bottom][left]+eye_sum[top][left];
    return (int)bird_div(sum,count);
}

/* Run only after a head is accepted. Require contrast in every direction
 * around the dark center, so a single dark edge cannot move the AF point. */
static void bird_eye_refine(const unsigned char *frame,const struct bird_roi *roi,u32 side,u32 *x,u32 *y)
{
    u32 radius=side/4u;
    if (radius<6u) radius=6u;
    if (radius>EYE_REFINE_RADIUS) radius=EYE_REFINE_RADIUS;
    u32 extent=radius+EYE_REFINE_BORDER,seed_x=*x,seed_y=*y;
    u32 left=seed_x>extent ? seed_x-extent : 0,top=seed_y>extent ? seed_y-extent : 0;
    u32 right=seed_x+extent+1u,bottom=seed_y+extent+1u;
    if (right>FACE_WIDTH) right=FACE_WIDTH;
    if (bottom>FACE_HEIGHT) bottom=FACE_HEIGHT;
    u32 width=right-left,height=bottom-top;
    for (u32 row=0;row<height;++row) {
        const unsigned char *line=frame+(top+row)*FACE_WIDTH+left;
        u32 sum=0;
        for (u32 col=0;col<width;++col) {
            sum+=line[col];
            eye_sum[row+1u][col+1u]=eye_sum[row][col+1u]+sum;
        }
    }

    int best=INT32_MIN;
    for (u32 half=1;half<=3u;++half) {
        u32 step=2u*half+1u,border=step+half,count=step*step;
        for (u32 row=border;row+border<height;++row) {
            int dy=(int)(top+row)-(int)seed_y;
            for (u32 col=border;col+border<width;++col) {
                int dx=(int)(left+col)-(int)seed_x;
                if ((u32)(dx*dx+dy*dy)>radius*radius || !bird_roi_contains(roi,left+col,top+row)) continue;
                int center=eye_patch_mean(col,row,half,count);
                int around[]={
                    eye_patch_mean(col-step,row,half,count),eye_patch_mean(col+step,row,half,count),
                    eye_patch_mean(col,row-step,half,count),eye_patch_mean(col,row+step,half,count)
                };
                int low=around[0],sum=around[0];
                for (u32 i=1;i<4u;++i) {
                    if (around[i]<low) low=around[i];
                    sum+=around[i];
                }
                if (low-center<EYE_CONTRAST_MIN) continue;
                int distance=(dx<0 ? -dx : dx)+(dy<0 ? -dy : dy);
                int score=2*(low-center)+sum/4-center-2*distance;
                if (score<=best) continue;
                best=score;
                *x=left+col;
                *y=top+row;
            }
        }
    }
}

#endif
