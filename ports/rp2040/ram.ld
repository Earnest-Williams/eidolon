ENTRY(rp2040_start)
MEMORY { SRAM (rwx) : ORIGIN = 0x20000000, LENGTH = 264K }
PHDRS { image PT_LOAD FLAGS(7); }
SECTIONS {
    .boot ORIGIN(SRAM) : { KEEP(*(.boot)) } > SRAM :image
    .vectors ALIGN(256) : { KEEP(*(.vectors)) } > SRAM :image
    .text : { *(.text .text.*) } > SRAM :image
    .rodata : { *(.rodata .rodata.*) } > SRAM :image
    .data : { *(.data .data.*) } > SRAM :image
    . = ALIGN(256); /* Keep UF2's last padded page out of BSS. */
    .bss ALIGN(256) (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > SRAM :image
    __stack_top = ORIGIN(SRAM) + LENGTH(SRAM);
    ASSERT((__stack_top - __bss_end) >= 8192, "include at least 8 KiB stack space")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .comment .note*) }
}
