/* Non-overlapping physical slices of aliased instruction/data SRAM.
 * Leave the high end of SRAM available to the first-stage boot ROM. */
ENTRY(_start)
MEMORY {
    IRAM (rx) : ORIGIN = 0x403b0000, LENGTH = 64K
    DRAM (rw) : ORIGIN = 0x3fc90000, LENGTH = 64K
}
PHDRS {
    code PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    .text ORIGIN(IRAM) : {
        KEEP(*(.text.rv32_start))
        *(.text .text.*)
        . = ALIGN(4);
    } > IRAM :code
    .data ORIGIN(DRAM) : {
        *(.rodata .rodata.* .srodata .srodata.*)
        *(.data .data.* .sdata .sdata.*)
        . = ALIGN(4);
    } > DRAM :data
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > DRAM :data
    __stack_top = ORIGIN(DRAM) + LENGTH(DRAM);
    ASSERT(__stack_top - __bss_end >= 4096, "reserve 4 KiB of DRAM for the stack")
    /DISCARD/ : { *(.eh_frame* .comment .note*) }
}
