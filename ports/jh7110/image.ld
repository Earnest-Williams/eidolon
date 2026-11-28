ENTRY(_start)
PHDRS {
    text PT_LOAD FLAGS(5);
    bss PT_LOAD FLAGS(6);
}
SECTIONS {
    /* Link against the VisionFive 2 run address but use only PC-relative
     * references so the same bytes also run at QEMU virt's run address. */
    . = 0x40200000;
    .text : { KEEP(*(.text.boot)) *(.text .text.*) } :text
    ASSERT(_start == 0x40200000, "header must start the Image")
    .rodata : { *(.rodata .rodata.* .srodata .srodata.*) } :text
    .data : { *(.data .data.* .sdata .sdata.* .got .got.*) } :text
    ASSERT(SIZEOF(.data) == 0, "Image must not have mutable data or GOT")
    .bss (NOLOAD) : {
        . = ALIGN(8);
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(8);
        __bss_end = .;
        . = ALIGN(16);
        . += 8192;
        __stack_top = .;
    } :bss
    __image_size = ABSOLUTE(. - _start);
    ASSERT(__image_size <= 65536, "unexpected Image size")
    /DISCARD/ : { *(.comment .note* .eh_frame*) }
}
