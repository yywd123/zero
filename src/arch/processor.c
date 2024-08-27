#include <arch/processor.h>

#define MAKE_GDT_CS64_ENTRY(dpl) (BIT(53) | BIT(47) | (((uint64_t)dpl & 3) << 45) | BIT(44) | BIT(43))
#define MAKE_GDT_DS64_ENTRY(dpl) (BIT(47) | (((uint64_t)dpl & 3) << 45) | BIT(44) | BIT(41))

static uint64_t gdt_table[] = {
		[0] = 0,
		[GDT_KERNEL_CS_IDX] = MAKE_GDT_CS64_ENTRY(0),
		[GDT_USER_CS_IDX] = MAKE_GDT_CS64_ENTRY(3),
		[GDT_TSS_IDX] = 0,
		[GDT_TSS_IDX + 1] = 0,
};

void processor_init_self() {
	struct __packed {
		uint16_t limit;
		uint64_t base;
	} gdtr = {
			.limit = sizeof(gdt_table) - 1,
			.base = (uint64_t)gdt_table,
	};

	__asm__ volatile(
			"cli;"
			"lgdt %0;"
			"pushq $1 << 3;"
			"leaq 3(%%rip), %%rax;"
			"pushq %%rax;"
			"lretq;"
			"mov $0, %%rax;"
			"mov %%rax, %%ds;"
			"mov %%rax, %%es;"
			"mov %%rax, %%fs;"
			"mov %%rax, %%gs;"
			"mov %%rax, %%ss;"
			// "mov $5 << 3, %rax;"
			// "ltr %rax"
			::"m"(gdtr));
}