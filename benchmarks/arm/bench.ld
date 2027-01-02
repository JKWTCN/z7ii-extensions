/* SPDX-License-Identifier: MIT */
/* Freestanding ARMv7-A Thumb-2 benchmark linker script.
 *
 * Memory map (default 32 MiB RAM mapped by benchmarks/arm_runner.py):
 *   0x00100000 .. __bss_end       .text.start, .text, .rodata, .data, .bss
 *   __stack_bottom .. __stack_top 64 KiB downward-growing stack (8-byte aligned)
 *   __arena_start  .. __ram_end   page-aligned scratch arena for large buffers
 *   0x02100000                    default __ram_end (32 MiB from base)
 */

ENTRY(_start)

__bench_base = 0x00100000;
__stack_size = 0x00010000; /* 64 KiB */
__ram_end    = 0x02100000; /* 32 MiB total RAM window */

SECTIONS
{
    . = __bench_base;

    .text : ALIGN(4) {
        __text_start = .;
        KEEP(*(.text.start))
        *(.text .text.*)
        *(.glue_7 .glue_7t)
        . = ALIGN(4);
        __text_end = .;
    }

    .rodata : ALIGN(8) {
        __rodata_start = .;
        *(.rodata .rodata.*)
        . = ALIGN(8);
        __rodata_end = .;
    }

    .data : ALIGN(8) {
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(8);
        __data_end = .;
    }

    .bss (NOLOAD) : ALIGN(8) {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    }

    .stack (NOLOAD) : ALIGN(8) {
        __stack_bottom = .;
        . += __stack_size;
        . = ALIGN(8);
        __stack_top = .;
    }

    . = ALIGN(4096);
    __arena_start = .;
    __heap_start = .;

    /DISCARD/ : {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.eh_frame*)
        *(.comment)
        *(.note*)
    }
}
