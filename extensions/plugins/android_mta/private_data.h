/* SPDX-License-Identifier: MIT */
/* The build includes this before each AirDrop and lwIP source file of the
 * wireless processor. wireless.c gives their data a cached view. So none of
 * it may be shared with another processor or with hardware. */
#pragma clang section bss=".bss.private"
