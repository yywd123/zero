#pragma GCC optimize("O0")

#include <zero/arch/processor.hpp>
#include <zero/arch/descriptor_tables.hpp>
#include <zero/arch/interrupt.hpp>

#include <zero/mm/page_allocator.hpp>

namespace zero::Arch::Processor {

static GlobalDescriptor gdt[7];
static InterruptDescriptor *idt = nullptr;
static TaskStateSegment tss;

void initialize() {
	gdt[0].clear();
	gdt[1].set(0, BIT(3));
	gdt[2].set(1, BIT(3));
	gdt[3].set(2, BIT(3));
	gdt[4].set(3, BIT(3));
	gdt[5].systemDescriptor()->set(&tss, sizeof(tss), TaskStateSegment::Available);

	idt = Interrupt::generateDescriptors((InterruptDescriptor *)Memory::PageAllocator::alloc4KPages(1));	//	idt的大小刚好一页

	loadDescriptors();
}

void loadDescriptors() {
	DescriptorTable gdtr(gdt, sizeof(gdt) / sizeof(GlobalDescriptor));
	DescriptorTable idtr(idt, 256);
	ASM("lgdt %0" ::"m"(gdtr));
	ASM("pushq $1 << 3;"
			"lea 3(%rip), %rax;"
			"pushq %rax;"
			"lretq;"
			"mov $0, %rax;"
			"mov %rax, %ds;"
			"mov %rax, %es;"
			"mov %rax, %fs;"
			"mov %rax, %gs;"
			"mov %rax, %ss;"
			"mov $5 << 3, %rax;"
			"ltr %rax");

	ASM("lidt %0" ::"m"(idtr));
}

}	 // namespace zero::Arch::Processor