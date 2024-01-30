#include <zero/arch/smp.hpp>
#include <zero/arch/paging.hpp>
#include <zero/arch/processor.hpp>

#include <zero/arch/apic.hpp>
#include <drivers/acpi/hpet.hpp>

#include <zero/mm/page_allocator.hpp>

#include <utils/lock.hpp>

extern_binary(ap);

static uint32_t __activeCores = 1;
static SpinLock __apLock;

//	现在smp可以正常启动 但因为多核的协调有点耗费精力 故先在单核环境下开发

namespace zero::Arch::SMP {

static void apMain() {
	Processor::loadDescriptors();
	// Paging::initialize();

	Arch::Apic::apInitialize();
	Arch::Apic::enableTimer();

	++__activeCores;
	__apLock.release();
	loop;
}

static void startUpAp(uint32_t apicId) {
	*((void **)0x7c10) = Memory::PageAllocator::alloc4KPages(4);

	__apLock.acquire();

	Apic::sendIpi(apicId, INTR_INIT | IPI_ASSERT);
	Apic::sendIpi(apicId, INTR_INIT);

	_iter(2) {
		Apic::sendIpi(apicId, INTR_STARTUP | (AP_BOOTSTRAP_ADDR >> PAGE_4KSHIFT));
	}
}

void startUpAllAps() {
	auto table = Drivers::Acpi::getTable<Drivers::Acpi::Madt>("APIC");
	if(!table) {
		printf("smp: can't get APIC table from acpi!");
		loop ASM("hlt");
	}

	__builtin_memcpy((void *)AP_BOOTSTRAP_ADDR, (const void *)&__ap, sizeof_binary(ap));
	ASM("mov %%cr3, %0"
			: "=r"(*((uintptr_t *)0x7c00)));
	*((uintptr_t *)0x7c08) = (uintptr_t)&apMain;
	bool x2apicEnabled = Apic::isX2apicEnabled();
	uint8_t bspId = 0;
	ASM("cpuid\n\t"
			"shrl $24, %%ebx"
			: "=b"(bspId)
			: "a"(1));
	uint8_t *p = table->data;
	uint32_t length = table->header.length - sizeof(Drivers::Acpi::Madt);
	while(length != 0) {
		Arch::Apic::MadtEntry *entry = (Arch::Apic::MadtEntry *)p;
		p += entry->length;
		length -= entry->length;
		if(entry->type == Arch::Apic::ProcessorAPIC) {
			Arch::Apic::ProcessorAPICEntry *e = (Arch::Apic::ProcessorAPICEntry *)entry;
			if(checkFlag(e->flags, BIT(0)) && e->apicID != bspId)
				startUpAp(e->apicID);
		} else if(entry->type == Apic::Processorx2APIC && x2apicEnabled) {
			Arch::Apic::Processorx2APICEntry *e = (Arch::Apic::Processorx2APICEntry *)entry;
			if(checkFlag(e->flags, BIT(0)))
				startUpAp(e->apicID);
		}
	}
}

uint32_t activeCores() {
	return __activeCores;
}

}	 // namespace zero::Arch::SMP