/* SPDX-License-Identifier: MIT */
/* 水平仪 and 黄金分割 outlines from the baseline menu face. */
#include "horizon_glyphs.h"

static const struct z72_menu_glyph glyphs[]={
    {0x0000,207,0x109e2fe2u+0x10a52u}, /* .notdef */
    {0x4eea,sizeof(instrument_simplified),(z72_u32)instrument_simplified}, /* 仪 */
    {0x5100,sizeof(instrument_traditional),(z72_u32)instrument_traditional}, /* 儀 */
    {0x5206,252,0x109e2fe2u+0x1ee35u}, /* 分 */
    {0x5272,277,0x10b664adu+0x188d2u}, /* 割 */
    {0x5e73,162,0x109e2fe2u+0x31629u}, /* 平 */
    {0x6c34,245,0x109e2fe2u+0x38586u}, /* 水 */
    {0x91d1,303,0x10972c2cu+0x26691u}, /* 金 */
    {0x9ec3,349,0x10972c2cu+0x3ef35u}, /* 黃 */
    {0x9ec4,312,0x109e2fe2u+0x2444au}  /* 黄 */
};
