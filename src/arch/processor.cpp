#pragma GCC optimize("O0")

#include <zero/arch/processor.hpp>
#include <zero/arch/descriptor_tables.hpp>
#include <zero/arch/interrupt.hpp>

#include <zero/mm/page_allocator.hpp>

namespace zero::Arch::Processor {

static GlobalDescriptor gdt[5];
static InterruptDescriptor *idt = nullptr;

void initialize() {
	gdt[0].clear();
	gdt[1].set(0, BIT(3));
	gdt[2].set(1, BIT(3));
	gdt[3].set(2, BIT(3));
	gdt[4].set(3, BIT(3));

	idt = Interrupt::generateDescriptors((InterruptDescriptor *)Memory::PageAllocator::alloc4KPages(1));	//	idt的大小刚好一页

	loadDescriptors();
}

void loadDescriptors() {
	DescriptorTable gdtr(gdt, 5);
	DescriptorTable idtr(idt, 256);
	ASM("lgdt %0" ::"m"(gdtr));
	ASM("pushq $1 << 3\n\t"
			"lea 3(%rip), %rax\n\t"
			"pushq %rax\n\t"
			"lretq\n\t"
			"mov $0, %rax\n\t"
			"mov %rax, %ds\n\t"
			"mov %rax, %es\n\t"
			"mov %rax, %fs\n\t"
			"mov %rax, %gs\n\t"
			"mov %rax, %ss\n\t");

	ASM("lidt %0" ::"m"(idtr));
}

}	 // namespace zero::Arch::Processor