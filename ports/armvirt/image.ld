ENTRY(_start)
SECTIONS {
 . = 0x40080000;
 .text : { KEEP(*(.text.boot)) *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 . = ALIGN(16);
 .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(16); __bss_end = .; }
 .stack (NOLOAD) : { . += 0x10000; __stack_end = .; }
 __image_end = .; __image_size = __image_end - _start;
 /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}
