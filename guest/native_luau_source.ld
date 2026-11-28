ENTRY(en_entry)
PHDRS {
  text PT_LOAD FILEHDR PHDRS FLAGS(5);
  ro PT_LOAD FLAGS(4);
  data PT_LOAD FLAGS(6);
  stack PT_GNU_STACK FLAGS(6);
}
SECTIONS {
    . = 0x60000000 + SIZEOF_HEADERS;
    .text : { __native_text_start = .; *(.text .text.*) __native_text_end = .; } :text
    . = ALIGN(4096);
    .rodata : { *(.rodata .rodata.*) } :ro
    .eh_frame_hdr : { __native_eh_hdr = .; *(.eh_frame_hdr) } :ro
    .eh_frame : { KEEP(*(.eh_frame)) *(.eh_frame.*) } :ro
    .gcc_except_table : { *(.gcc_except_table .gcc_except_table.*) } :ro
    .init_array : {
        __native_init_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __native_init_end = .;
    } :ro
    . = ALIGN(4096);
    .data : { *(.data .data.*) } :data
    .bss : { *(.bss .bss.*) } :data
    /DISCARD/ : { *(.comment) *(.note*) *(.llvm_addrsig) }
    ASSERT(. < 0x60400000, "native guest image exceeds its ELF window")
}
