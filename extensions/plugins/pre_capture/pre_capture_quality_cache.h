/* SPDX-License-Identifier: MIT */
/* A capture job owns one exposure, with one or two native file outputs. */
static void quality_select(void)
{
    quality_setting=pre_capture_format();
    quality_mask=quality_setting==0 ? 3u : quality_setting==1 ? 2u : 1u;
}
