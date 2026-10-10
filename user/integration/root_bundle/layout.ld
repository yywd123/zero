ENTRY(_start)
PHDRS { code PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); }
SECTIONS {
 . = DEFINED(ROOT_TEXT_BASE) ? ROOT_TEXT_BASE : 0x1000000;
 .text : { *(.text.entry) *(.text*) *(.rodata*) } :code
 . = DEFINED(ROOT_DATA_BASE) ? ROOT_DATA_BASE : 0x1800000;
 .bss (NOLOAD) : { _bss_start = .; *(.bss*) } :data
 _bss_page_end = ALIGN(4096);
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
