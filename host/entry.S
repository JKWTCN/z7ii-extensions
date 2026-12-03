/* SPDX-License-Identifier: MIT */
.syntax unified
.thumb
.section .text.entry,"ax",%progbits
.global extension_init_hook
.thumb_func
extension_init_hook:
    push {r4, lr}
    ldr r0, =0xb1819af4
    ldr r1, =0x1044e158
    ldr r3, =0x10361083
    blx r3
    bl extension_boot
    pop.w {r4, lr}
    ldr pc, =0x1044e01f
.ltorg
