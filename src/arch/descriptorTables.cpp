#include <zero/arch/descriptorTables.hpp>

template<typename T>
struct _DescriptorTable {
	uint16_t size;
	Ptr<T> descriptor;

	_DescriptorTable(Ptr<T> desc, uint16_t descCount) :
		size(sizeof(T) * descCount - 1), descriptor(desc) {
	}
} __packed;

template<typename T>
using DescriptorTable = struct _DescriptorTable<T>;

namespace zero::Arch::DescriptorTables {

void load(GlobalDescriptor *gdt, uint16_t gdtEntryCount, InterruptDescriptor idt[256]) {
	ASM("lgdt %0" ::"m"(DescriptorTable<GlobalDescriptor>(gdt, gdtEntryCount)));
	ASM("pushq $1 << 3\n\t"	 //  内核代码段选择子(1 << 3)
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

	ASM("lidt %0" ::"m"(DescriptorTable<InterruptDescriptor>(idt, 256)));
}

}	 // namespace zero::Arch::DescriptorTables