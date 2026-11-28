ENTRY(am3358_start)
MEMORY {
    /* Conservative 48 KiB slice after the ROM-reserved first KiB. */
    SRAM (rwx) : ORIGIN = 0x402f0400, LENGTH = 48K
}
PHDRS { image PT_LOAD FLAGS(7); }
SECTIONS {
    .boot ORIGIN(SRAM) : { KEEP(*(.boot)) } > SRAM :image
    .text : { *(.text .text.*) } > SRAM :image
    .rodata : { *(.rodata .rodata.*) } > SRAM :image
    .data : { *(.data .data.*) . = ALIGN(4); } > SRAM :image
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > SRAM :image
    __stack_top = ORIGIN(SRAM) + LENGTH(SRAM);
    ASSERT((__stack_top - __bss_end) >= 8192, "include at least 8 KiB stack space")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .comment .note*) }
}
