ENTRY(_start)
MEMORY { RAM (rwx) : ORIGIN = 0, LENGTH = 8K }
PHDRS { boot PT_LOAD FLAGS(7); }
SECTIONS {
    .text ORIGIN(RAM) : {
        KEEP(*(.text.serv_start))
        *(.text .text.*)
        . = ALIGN(4);
    } > RAM :boot
    .data : {
        *(.rodata .rodata.* .srodata .srodata.*)
        *(.data .data.* .sdata .sdata.*)
        . = ALIGN(4);
    } > RAM :boot
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM :boot
    __stack_top = ORIGIN(RAM) + LENGTH(RAM);
    ASSERT(__stack_top - __bss_end >= 2048, "reserve at least 2 KiB for stack")
    /DISCARD/ : { *(.eh_frame* .comment .note*) }
}
