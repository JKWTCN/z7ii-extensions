/* SPDX-License-Identifier: MIT */
/* Minimal freestanding Thumb-2 entry stub for Unicorn ARMv7 execution.
 *
 * Expects RAM (including zeroed .bss) to be mapped by the runner.
 * Forwards incoming r0-r3 arguments directly to bench_main(...) and halts
 * cleanly at _bench_halt (bkpt #0) with r0 holding the return value.
 */
.syntax unified
.thumb
.arch armv7-a

.section .text.start,"ax",%progbits
.global _start
.global _bench_halt
.type _start, %function
.thumb_func
_start:
    ldr sp, =__stack_top
    bl bench_main
.thumb_func
_bench_halt:
    bkpt #0
1:
    b 1b
.size _start, . - _start
.ltorg
