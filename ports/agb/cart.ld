ENTRY(agb_cart)
MEMORY {
    CART (rx) : ORIGIN = 0x08000000, LENGTH = 32M
    IWRAM (rw) : ORIGIN = 0x03000000, LENGTH = 32K
}
PHDRS {
    cart PT_LOAD FLAGS(5);
    ram PT_LOAD FLAGS(6);
}
SECTIONS {
    .cart ORIGIN(CART) : { KEEP(*(.cart)) } > CART :cart
    ASSERT(SIZEOF(.cart) == 192, "cartridge header must be 192 bytes")
    .text : { *(.text.agb_start) *(.text .text.*) } > CART :cart
    .rodata : { *(.rodata .rodata.*) } > CART :cart
    .data : { *(.data .data.*) } > IWRAM :ram
    ASSERT(SIZEOF(.data) == 0, "seed does not copy initialized data")
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > IWRAM :ram
    __stack_top = 0x03007f00;     /* keep the BIOS reserved top area untouched */
    ASSERT(__stack_top - __bss_end >= 4096, "reserve 4 KiB stack")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .comment .note*) }
}
