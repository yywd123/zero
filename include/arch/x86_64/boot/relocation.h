#pragma once

#include <third-party/musl/elf.h>

void x86_boot_relocate(Elf64_Dyn *dynamic_begin, Elf64_Dyn *dynamic_end,
	uintptr_t source_base, uintptr_t source_end,
	uintptr_t destination_base);
