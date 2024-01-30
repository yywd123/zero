#include <zero/arch/processor.hpp>
#include <zero/arch/descriptor_tables.hpp>
#include <zero/arch/interrupt.hpp>

#include <zero/mm/page_allocator.hpp>

namespace zero::Arch::Processor {

static GlobalDescriptor gdt[4];

void initializeProcessor() {
	gdt[0].clear();
	gdt[1].set(0, BIT(3));

	loadDescriptors();
}

void loadDescriptors() {
	ASM("lgdt %0" ::"m"(DescriptorTable(gdt, 4)));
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

	ASM("lidt %0" ::"m"(DescriptorTable(
			Interrupt::generateDescriptors((InterruptDescriptor *)Memory::PageAllocator::alloc4KPages(1)),	//	idt的大小刚好一页
			256)));
}

}	 // namespace zero::Arch::Processor