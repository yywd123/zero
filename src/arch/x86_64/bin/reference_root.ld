OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

/*
 * root 映像槽的固定布局：prelinked 在 0x400000、单一 RX 段、无 .data/.bss/relocation。
 * 这份脚本服务所有占用该槽的映像（参考 root、模板 root、integration 的两个成员），
 * 所以它约束的是"root 映像"这件事，不是某个 occupant 的实现。
 */
PHDRS
{
	text PT_LOAD FLAGS(5);
}

SECTIONS
{
	. = 0x400000;
	.text :
	{
		/* entry 必须落在段首：Kernel 把映像按 offset-0 交付并直接跳到入口。 */
		KEEP(*(.text.root_start))
		KEEP(*(.text.production_member_registry_child))
		*(.text .text.*)
	} :text
	.rodata : { *(.rodata .rodata.*) } :text

	.data : { *(.data .data.*) }
	.bss : { *(.bss .bss.* COMMON) }
	.relocations : { *(.rel.* .rela.*) }

	/DISCARD/ :
	{
		*(.comment)
		*(.eh_frame .eh_frame_hdr)
		*(.note.GNU-stack .note.gnu.property)
	}

	ASSERT(SIZEOF(.data) == 0, "root image must not contain .data")
	ASSERT(SIZEOF(.bss) == 0, "root image must not contain .bss")
	ASSERT(SIZEOF(.relocations) == 0,
		"root image must not contain relocations")
}
