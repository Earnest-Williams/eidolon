ENTRY(_start)
MEMORY {
    /* The original HiFive1 bootloader and QEMU sifive_e reset use this
     * address. The HiFive1 Rev B bootloader uses a different address. */
    FLASH (rx) : ORIGIN = 0x20400000, LENGTH = 1M
    DTIM (rw) : ORIGIN = 0x80000000, LENGTH = 16K
}
PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    .text : {
        KEEP(*(.text.rv32_start))
        *(.text .text.*)
    } > FLASH :text
    ASSERT(_start == ORIGIN(FLASH), "the FE310 reset stub must reach Eidolon's entry")
    .rodata : { *(.rodata .rodata.* .srodata .srodata.*) } > FLASH :text
    .data : { *(.data .data.* .sdata .sdata.*) } > DTIM :data
    ASSERT(SIZEOF(.data) == 0, "the FE310 seed does not copy initialized data")
    .bss (NOLOAD) : {
        . = ALIGN(4);
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > DTIM :data
    __stack_top = ORIGIN(DTIM) + LENGTH(DTIM);
    ASSERT(__stack_top - __bss_end >= 4096, "reserve 4 KiB of DTIM for stack")
    /DISCARD/ : { *(.comment .note* .eh_frame*) }
}
