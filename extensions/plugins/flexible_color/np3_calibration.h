/* SPDX-License-Identifier: MIT */
#ifndef Z72_NP3_CALIBRATION_H
#define Z72_NP3_CALIBRATION_H

#include "flexible_style_tables.h"

#define Z72_CAL_MAGIC 0x3143504eu /* NPC1 */
#define Z72_CAL_RGB_LIMIT 512
#define Z72_CAL_CPXS_LIMIT 128

struct z72_np3_calibration {
    uint32_t bytes, hash;
    int16_t rgb[3][9];
    int16_t cpxs[6][4];
    uint16_t reserved;
};
_Static_assert(sizeof(struct z72_np3_calibration)==112,"NPC1 record layout");

struct z72_np3_calibration_file {
    uint32_t magic, count;
    struct z72_np3_calibration records[];
};
_Static_assert(offsetof(struct z72_np3_calibration_file,records)==8,"NPC1 header layout");
#define Z72_CAL_OVERHEAD 12u /* Header and checksum. */

static inline uint32_t z72_np3_hash(const void *data,unsigned bytes)
{
    const unsigned char *source=data;
    uint32_t hash=2166136261u;
    for(unsigned i=0;i<bytes;++i) hash=(hash^source[i])*16777619u;
    return hash;
}

static inline int z72_cal_size_valid(unsigned bytes)
{
    return bytes>=Z72_CAL_OVERHEAD &&
           (bytes-Z72_CAL_OVERHEAD)%sizeof(struct z72_np3_calibration)==0;
}

static inline int z72_cal_key_less(const struct z72_np3_calibration *record,uint32_t bytes,uint32_t hash)
{
    return record->bytes<bytes || (record->bytes==bytes && record->hash<hash);
}

static inline void z72_cal_sift(struct z72_np3_calibration *records,unsigned root,unsigned count)
{
    struct z72_np3_calibration record=records[root];
    while(root<count/2u) {
        unsigned child=2u*root+1u;
        if(child+1u<count && z72_cal_key_less(&records[child],records[child+1u].bytes,records[child+1u].hash))
            ++child;
        if(!z72_cal_key_less(&record,records[child].bytes,records[child].hash))
            break;
        records[root]=records[child];
        root=child;
    }
    records[root]=record;
}

static inline unsigned z72_cal_count(struct z72_np3_calibration_file *file,unsigned bytes)
{
    if(!z72_cal_size_valid(bytes) || file->magic!=Z72_CAL_MAGIC ||
       file->count!=(bytes-Z72_CAL_OVERHEAD)/sizeof(file->records[0]))
        return 0;
    const unsigned char *data=(const void *)file;
    const unsigned char *tail=data+bytes-4u;
    uint32_t checksum=(uint32_t)tail[0]|((uint32_t)tail[1]<<8)|
                      ((uint32_t)tail[2]<<16)|((uint32_t)tail[3]<<24);
    if(checksum!=z72_np3_hash(data,bytes-4u))
        return 0;
    struct z72_np3_calibration *records=file->records;
    for(unsigned i=0;i<file->count;++i) {
        const struct z72_np3_calibration *record=&records[i];
        if(record->bytes<8u || record->bytes>=4096u || record->reserved)
            return 0;
        for(unsigned c=0;c<3;++c)
            for(unsigned j=0;j<9;++j)
                if(record->rgb[c][j]<-Z72_CAL_RGB_LIMIT || record->rgb[c][j]>Z72_CAL_RGB_LIMIT)
                    return 0;
        for(unsigned c=0;c<6;++c)
            for(unsigned j=0;j<4;++j)
                if(record->cpxs[c][j]<-Z72_CAL_CPXS_LIMIT || record->cpxs[c][j]>Z72_CAL_CPXS_LIMIT)
                    return 0;
    }
    /* Sort after checking the on-disk checksum. This keeps duplicate checks
     * from growing quadratically and allows binary search by content key. */
    for(unsigned i=file->count/2u;i>0;--i)
        z72_cal_sift(records,i-1u,file->count);
    for(unsigned end=file->count;end>1u;--end) {
        struct z72_np3_calibration last=records[end-1u];
        records[end-1u]=records[0];
        records[0]=last;
        z72_cal_sift(records,0,end-1u);
    }
    for(unsigned i=1;i<file->count;++i)
        if(records[i-1u].bytes==records[i].bytes && records[i-1u].hash==records[i].hash)
            return 0;
    return file->count;
}

static inline const struct z72_np3_calibration *z72_cal_find(
    const struct z72_np3_calibration_file *file,uint32_t bytes,uint32_t hash)
{
    unsigned first=0,end=file->count;
    while(first<end) {
        unsigned mid=first+(end-first)/2u;
        const struct z72_np3_calibration *record=&file->records[mid];
        if(record->bytes==bytes && record->hash==hash)
            return record;
        if(z72_cal_key_less(record,bytes,hash))
            first=mid+1u;
        else
            end=mid;
    }
    return 0;
}

static inline void z72_cal_apply(struct z72_style_fixed *style,const struct z72_np3_calibration *record)
{
    for(unsigned c=0;c<3;++c) {
        int previous=0;
        for(unsigned i=0;i<129;++i) {
            unsigned j=i/16u;
            int left=record->rgb[c][j], offset=left;
            if(i<128u)
                offset+=(record->rgb[c][j+1u]-left)*(int)(i%16u)/16;
            int value=style->rgb[c][i]+offset;
            previous=value<previous ? previous : value>4095 ? 4095 : value;
            style->rgb[c][i]=(uint16_t)previous;
        }
    }
    for(unsigned c=0;c<6;++c)
        for(unsigned i=0;i<32;++i) {
            unsigned j=i/8u;
            int left=record->cpxs[c][j], right=record->cpxs[c][(j+1u)%4u];
            int value=style->cpxs_delta[c][i]+left+(right-left)*(int)(i%8u)/8;
            style->cpxs_delta[c][i]=(int16_t)(value<-1023 ? -1023 : value>1023 ? 1023 : value);
        }
}

#endif
