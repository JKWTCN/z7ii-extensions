/* SPDX-License-Identifier: MIT */
#ifndef Z72_PIXEL_SHIFT_NEF_H
#define Z72_PIXEL_SHIFT_NEF_H

#include "nef_file.h"

enum {
    PIXEL_RAW_WIDTH=NX_RAW_WIDTH, PIXEL_RAW_HEIGHT=NX_RAW_HEIGHT, PIXEL_WIDTH=NX_IMAGE_WIDTH, PIXEL_HEIGHT=NX_IMAGE_HEIGHT,
    PIXEL_LEFT=NX_IMAGE_LEFT, PIXEL_TOP=NX_IMAGE_TOP, PIXEL_ROW_BYTES=NX_ROW_BYTES
};
enum {
    PIXEL_FILE_ERROR=0x10c, PIXEL_LAYOUT_ERROR, PIXEL_MEMORY_ERROR, PIXEL_READ_CANCELLED=0x110
};

struct pixel_nef_source {
    char path[96];
    z72_u32 strip,size,orientation,black[3],file[10];
};

unsigned pixel_nef_tag(z72_u32 id,z72_u32 group,unsigned frame,unsigned shots);
unsigned pixel_nef_inspect(z72_u32 id,struct pixel_nef_source *source);
int pixel_nef_open(struct pixel_nef_source *source);
int pixel_nef_read(struct pixel_nef_source *source,unsigned row,unsigned rows,
                   unsigned char *input,unsigned short *pixels);
int pixel_nef_close(struct pixel_nef_source *source);

#endif
