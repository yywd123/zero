#include <boot/relocation.h>

#include <kernel/panic.h>

void x86_boot_relocate(Elf64_Dyn *dynamic_begin, Elf64_Dyn *dynamic_end,
		uintptr_t source_base, uintptr_t source_end,
		uintptr_t destination_base) {
	uint64_t total_size = 0;
	uint64_t entry_size = 0;
	uint64_t rela_offset = 0;
	bool found_null = false;
	bool found_rela = false;
	if(!dynamic_begin || !dynamic_end || dynamic_begin >= dynamic_end
			|| source_base >= source_end
			|| (uintptr_t)dynamic_begin < source_base
			|| (uintptr_t)dynamic_end > source_end
			|| ((uintptr_t)dynamic_end - (uintptr_t)dynamic_begin)
				% sizeof(Elf64_Dyn) != 0)
		panic("relocate: invalid image or dynamic bounds");
	for(Elf64_Dyn *entry = dynamic_begin; entry < dynamic_end; ++entry) {
		if(entry->d_tag == DT_NULL) {
			found_null = true;
			break;
		}
		if(entry->d_tag == DT_RELA) {
			if(found_rela && rela_offset != entry->d_un.d_ptr)
				panic("relocate: conflicting DT_RELA entries");
			rela_offset = entry->d_un.d_ptr;
			found_rela = true;
		}
		if(entry->d_tag == DT_RELASZ) total_size = entry->d_un.d_val;
		if(entry->d_tag == DT_RELAENT) entry_size = entry->d_un.d_val;
	}
	if(!found_null) panic("relocate: dynamic table has no DT_NULL");
	if(total_size == 0) {
		if(found_rela || entry_size != 0)
			panic("relocate: inconsistent empty RELA metadata");
		return;
	}
	if(!found_rela || entry_size != sizeof(Elf64_Rela)
			|| total_size % entry_size != 0)
		panic("relocate: malformed RELA metadata size=%lu entry=%lu",
			total_size, entry_size);
	if(rela_offset > source_end - source_base
			|| total_size > source_end - source_base - rela_offset)
		panic("relocate: RELA table is outside loaded image");
	Elf64_Rela *rela = (Elf64_Rela *)(source_base + rela_offset);
	for(uint64_t i = 0; i < total_size / entry_size; ++i, ++rela) {
		uint32_t type = ELF64_R_TYPE(rela->r_info);
		if(type == R_X86_64_NONE) continue;
		if(type != R_X86_64_RELATIVE)
			panic("relocate: unsupported relocation type %u", type);
		if(rela->r_offset > source_end - source_base
				|| sizeof(uintptr_t) > source_end - source_base - rela->r_offset
				|| rela->r_offset > UINTPTR_MAX - destination_base)
			panic("relocate: destination is outside loaded image");
		uintptr_t value;
		if(rela->r_addend >= 0) {
			if((uint64_t)rela->r_addend > UINTPTR_MAX - destination_base)
				panic("relocate: positive addend overflow");
			value = destination_base + (uintptr_t)rela->r_addend;
		} else {
			uint64_t magnitude = (uint64_t)(-(rela->r_addend + 1)) + 1;
			if(magnitude > destination_base)
				panic("relocate: negative addend underflow");
			value = destination_base - magnitude;
		}
		*(uintptr_t *)(destination_base + rela->r_offset) = value;
	}
}
