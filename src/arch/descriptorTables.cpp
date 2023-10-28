#include <zero/arch/descriptorTables.hpp>

namespace zero::Arch::DescriptorTables {

void load(GlobalDescriptor *gdt, uint16_t gdtEntryCount, InterruptDescriptor idt[256]) {
	if(gdt) {
		ASM("lgdt %0" ::"m"(DescriptorTable(gdt, gdtEntryCount)));
		ASM("pushq $1 << 3\n\t"
				"lea 3(%rip), %rax\n\t"
				"pushq %rax\n\t"
				"lretq\n\t"
				"mov $0, %rax\n\t"
				"mov %rax, %ds\n\t"
				"mov %rax, %es\n\t"
				"mov %rax, %fs\n\t"
				"mov %rax, %gs\n\t"
				"mov %rax, %ss\n\t"
				"mov $5 << 3, %ax\n\t"
				"ltr %ax\n\t");
	}

	if(idt) {
		ASM("lidt %0" ::"m"(DescriptorTable(idt, 256)));
	}
}

}	 // namespace zero::Arch::DescriptorTables