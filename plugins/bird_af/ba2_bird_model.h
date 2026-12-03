/* SPDX-License-Identifier: MIT */
#ifndef Z72_BA2_BIRD_MODEL_H
#define Z72_BA2_BIRD_MODEL_H

/* Hybrid from v19 followed by stock item-13 stages 0, 1, 2, 3, and 7. */
static const struct { unsigned char nodes[6],comparison[3]; } trees[]={
    {{0x34,0xf7,0xa3,0xa5,0x28,0x02},{76,57,38}},
    {{0x34,0x37,0x37,0xc6,0x72,0x02},{76,63,24}},
    {{0x49,0xf1,0xa3,0xa5,0x28,0x02},{34,57,38}},
    {{0xd9,0x90,0x1d,0xbb,0x09,0x03},{14,89,24}},
    {{0x31,0xbe,0xbb,0x85,0xae,0x01},{40,61,9}},
    {{0x48,0xe3,0xda,0xfe,0xf7,0x00},{8,8,82}}
};
/* Preserve the reordered v31 prefix. Use its score to recover the first six tree responses. */
static const signed char projection_weights[]={-16,2,32,-4,-8,1};
static const unsigned char tree_order[]={2,0,1,3,4,5};
enum { TREES=sizeof(trees)/sizeof(trees[0]) };

static void encode_stage(unsigned char *nodes,unsigned char *comparisons,u32 record,
                         const unsigned char *positions,const unsigned char *thresholds,
                         u32 inverted,u32 weight)
{
    unsigned char *node_row=nodes+6u*record,*comparison_row=comparisons+4u*record;
    for (u32 byte=0;byte<6u;++byte) node_row[byte]=positions[byte];
    for (u32 byte=0;byte<3u;++byte) comparison_row[byte]=thresholds[byte];
    node_row[5]=(node_row[5]&~4u)|(inverted ? 4u : 0u);
    comparison_row[3]=weight|(inverted ? 0x80u : 0u);
}

static void build_bird_prefix(unsigned char *nodes,u32 first_tail)
{
    unsigned char *comparisons=nodes+6u*TABLE_RECORDS;
    u32 record=0;
    for (u32 slot=0;slot<TREES;++slot) {
        u32 tree=tree_order[slot];
        int weight=projection_weights[tree];
        u32 pairs=(u32)(weight<0 ? -weight : weight);
        for (u32 i=0;i<2u*pairs;++i)
            encode_stage(nodes,comparisons,record++,trees[tree].nodes,trees[tree].comparison,weight<0,WEIGHT_CODE);
    }
    for (;record<first_tail;++record)
        encode_stage(nodes,comparisons,record,trees[0].nodes,trees[0].comparison,record&1u,WEIGHT_CODE);
}

static void encode_tail_pair(unsigned char *nodes,u32 record,u32 donor,int inverted)
{
    unsigned char *comparisons=nodes+6u*TABLE_RECORDS;
    const unsigned char *positions=(const void *)(RESOURCE_ROM+TABLE6+6u*donor);
    const unsigned char *thresholds=(const void *)(RESOURCE_ROM+TABLE4+4u*donor);
    /* Opposite flags with neighboring weights add one signed tree response. */
    encode_stage(nodes,comparisons,record,positions,thresholds,inverted,WEIGHT_CODE+1u);
    encode_stage(nodes,comparisons,record+1u,positions,thresholds,!inverted,WEIGHT_CODE);
}

#endif
