#include <zero/arch/processor.hpp>
#include <zero/arch/descriptorTables.hpp>
#include <zero/arch/interrupt.hpp>

#include <utils/logger.hpp>

namespace zero::Arch {

static DescriptorTables::GlobalDescriptor gdt[7];
static DescriptorTables::InterruptDescriptor idt[256];
static DescriptorTables::TaskStateSegment tss;

void __attr(naked, noreturn) nullHandler() {
	Utils::Logger::log(LogLevel::INFO, "intr");
	ASM("iretq");
}

void initializeProcessor() {
	ASM("cli");
	gdt[0].clear();
	gdt[1].set(0, BIT(3));

	gdt[5].toSystemGlobalDescriptor()->set(&tss, sizeof(DescriptorTables::TaskStateSegment), DescriptorTables::SystemGlobalDescriptor::DescriptorFlag::TSS_AVALIABLE);

	Interrupt::generateInterruptDescriptor(idt);

	DescriptorTables::load(gdt, 7, idt);
}

}	 // namespace zero::Arch