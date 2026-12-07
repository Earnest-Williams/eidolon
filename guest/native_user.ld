ENTRY(en_entry)
PHDRS {
  text PT_LOAD FILEHDR PHDRS FLAGS(5);
  data PT_LOAD FLAGS(6);
  stack PT_GNU_STACK FLAGS(6);
}
SECTIONS {
    . = 0x60000000 + SIZEOF_HEADERS;
    .text : { *(.text .text.*) *(.rodata .rodata.*) } :text
    . = ALIGN(4096);
    .data : { *(.data .data.*) } :data
    .bss : { *(.bss .bss.*) } :data
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.llvm_addrsig) }
    /* File bytes stay in the 4 MiB image window; zero-filled statics may
       run on to the end of the program range. */
    ASSERT(ADDR(.bss) <= 0x60400000, "native guest image exceeds its ELF window")
    ASSERT(. <= 0x80000000, "native guest statics exceed the program range")
}
