ENTRY(gu_entry)
SECTIONS {
  . = 0x100200000;
  .worker : { *(.text.gu_entry) *(.text .text.*) *(.rodata .rodata.*) }
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) *(.llvm_addrsig) }
  ASSERT(SIZEOF(.worker) <= 16384, "guest worker exceeds RX mapping")
  .unexpected : { *(.data .data.*) *(.bss .bss.*) *(.got*) }
  ASSERT(SIZEOF(.unexpected) == 0, "guest requires an unimplemented data segment")
}
