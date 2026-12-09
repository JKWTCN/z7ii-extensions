/* SPDX-License-Identifier: MIT */
.syntax unified
.thumb
.section .text.entry,"ax",%progbits
.global z72_slave_request_hook
.thumb_func
z72_slave_request_hook:
    push.w {r0-r3, r12, lr}
    bl z72_slave_receive_request
    cmp r0, #0
    pop.w {r0-r3, r12, lr}
    bne 1f
    push.w {r0-r8, lr}
    ldr pc, =0x100b5d27
1:  bx lr
.ltorg
