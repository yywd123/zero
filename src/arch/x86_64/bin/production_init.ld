OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

PHDRS
{
	text PT_LOAD FLAGS(5);
}

SECTIONS
{
	. = 0x400000;
	__production_init_image_start = .;
	.text :
	{
		KEEP(*(.text.production_init_start))
		KEEP(*(.text.production_member_registry_child))
		KEEP(*(.text.production_member_debug_child))
		KEEP(*(.text.production_member_com2_child))
		KEEP(*(.text.production_member_vga_child))
		*(.text .text.*)
	} :text
	.rodata : { *(.rodata .rodata.*) } :text
	__production_init_image_end = .;

	.data : { *(.data .data.*) }
	.bss : { *(.bss .bss.* COMMON) }
	.relocations : { *(.rel.* .rela.*) }

	/DISCARD/ :
	{
		*(.comment)
		*(.eh_frame .eh_frame_hdr)
		*(.note.GNU-stack .note.gnu.property)
	}

	ASSERT(SIZEOF(.data) == 0, "production init must not contain .data")
	ASSERT(SIZEOF(.bss) == 0, "production init must not contain .bss")
	ASSERT(SIZEOF(.relocations) == 0,
		"production init must not contain relocations")
}
