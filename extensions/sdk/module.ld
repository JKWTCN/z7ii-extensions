ENTRY(z72_main)
SECTIONS {
    . = 0;
    __module_base = .;
    .z72_peer : { KEEP(*(.z72_peer)) }
    /* The build gives these names to files that run from the wireless
     * processor's cached view. See sdk/network/wireless.c. */
    .cached : { cached-*.o(.text .text.* .rodata .rodata.*) }
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) *(.got .got.*) }
    . = ALIGN(64);
    __image_end = .;
    .cached_bss (NOLOAD) : { cached-*.o(.bss .bss.* COMMON) }
    . = ALIGN(64);
    .bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) }
    . = ALIGN(4);
    __memory_end = .;
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) }
}
