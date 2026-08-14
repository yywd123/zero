/* modified from gnu-efi */
OUTPUT_FORMAT("elf64-x86-64", "elf64-x86-64", "elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)
SECTIONS
{
  . = 0;
  __image_base = .;
  /* .hash and/or .gnu.hash MUST come first! */
  .hash : { *(.hash) }
  .gnu.hash : { *(.gnu.hash) }
  . = ALIGN(4096);
  .eh_frame : { *(.eh_frame) }
  .gcc_except_table : { *(.gcc_except_table*) }
  . = ALIGN(4096);
  .text :
  {
   _text = .;
   *(.text)
   *(.text.*)
   *(.gnu.linkonce.t.*)
   *(.plt)
   . = ALIGN(16);
  }
  _etext = .;
  _text_size = _etext - _text;
  . = ALIGN(4096);
  .reloc :
  {
   /*
    * UEFI loads the PE image at an implementation-selected address.  Keep a
    * real DIR64 relocation block so conforming loaders may relocate an image
    * whose preferred ImageBase is zero.  The adjusted sentinel is otherwise
    * unused; the kernel still applies its ELF .rela.dyn table to itself.
    */
   LONG(_pe_reloc_target)
   LONG(12)
   SHORT(0xa000)
   SHORT(0)
   KEEP (*(.reloc))
  }

  . = ALIGN(4096);
  .data :
  {
   _data = .;
   _pe_reloc_target = .;
   QUAD(0)
   *(.got.plt)
   *(.got)
   *(.data*)
   *(.sdata)

   . = ALIGN(16);
    __global_list_heads_begin = .;
    KEEP(*(.__glob_list))
    __global_list_heads_end = .;

    . = ALIGN(16);
    __stage_hooks_begin = .;
    KEEP(*(.__stage_hook))
    __stage_hooks_end = .;

    . = ALIGN(8);
    __builtin_drivers_begin = .;
    KEEP(*(.builtin_drivers))
    __builtin_drivers_end = .;

   *(.sbss)
   *(.scommon)
   *(.dynbss)
   *(.bss*)
   *(COMMON)
   *(.rel.local)
  }
  .note.gnu.build-id :
  {
    __gnu_build_id_start = .;
    *(.note.gnu.build-id)
    __gnu_build_id_end = .;
  }

  _edata = .;
  _data_size = _edata - _etext;
  . = ALIGN(4096);
  .dynamic  :
  {
    __dynamic_begin = .;
    *(.dynamic)
    __dynamic_end = .;
  }
  . = ALIGN(4096);
  .rela.dyn :
  {
    *(.rela.text*)
    *(.rela.data*)
    *(.rela.got)
    *(.rela.dyn)
    *(.rela.stab)
    *(.rela.init_array*)
    *(.rela.fini_array*)
    *(.rela.ctors*)
    *(.rela.dtors*)
  }
  . = ALIGN(4096);
  .rela.plt : { *(.rela.plt) }
  . = ALIGN(4096);
  .rodata : { *(.rodata*) }
  . = ALIGN(4096);
  .production_init :
  {
    PROVIDE(__production_init_section_start = .);
    KEEP(*(.production_init))
    PROVIDE(__production_init_section_end = .);
  }
  __image_link_end = .;
  . = ALIGN(4096);
  .dynsym   : { *(.dynsym) }
  . = ALIGN(4096);
  .dynstr   : { *(.dynstr) }
  . = ALIGN(4096);
  .ignored.reloc :
  {
    *(.rela.reloc)
    *(.note.GNU-stack)
  }
  .comment 0 : { *(.comment) }

}
