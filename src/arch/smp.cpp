#include <zero/arch/smp.hpp>
#include <zero/arch/paging.hpp>

#include <drivers/acpi/apic.hpp>
#include <drivers/acpi/hpet.hpp>

#include <zero/mm/pageAllocator.hpp>

#include <utils/logger.hpp>

using namespace Drivers::Acpi;

extern_binary(ap);

static uint32_t __activeCores = 1;
static SpinLock __apLock;
namespace zero::Arch::SMP {

static void apMain() {
	++__activeCores;
	__apLock.release();
	loop;
}

static void startUpAp(uint32_t apicId) {
	*((void **)0x7c10) = Memory::PageAllocator::alloc4KPages(4);

	__apLock.acquire();

	Apic::sendIpi(apicId, Apic::INTR_INIT | Apic::IPI_ASSERT);
	Apic::sendIpi(apicId, Apic::INTR_INIT);

	_iter(2) {
		Apic::sendIpi(apicId, Apic::INTR_STARTUP | (apBootstrap >> Paging::PAGE_4KSHIFT));
	}
}

void startUpAllAps(Madt *table) {
	__builtin_memcpy((void *)apBootstrap, (const void *)&__ap, sizeof_binary(ap));
	*((uintptr_t *)0x7c00) = (uintptr_t)Arch::Paging::getPageLevelMax();
	*((uintptr_t *)0x7c08) = (uintptr_t)&apMain;
	bool x2apicEnabled = Apic::isX2apicEnabled();
	uint8_t bspId = 0;
	ASM("cpuid\n\t"
			"shrl $24, %%ebx"
			: "=b"(bspId)
			: "a"(1));
	uint8_t *p = table->data;
	uint32_t length = table->header.length - sizeof(Madt);
	while(length != 0) {
		Apic::MadtEntry *entry = (Apic::MadtEntry *)p;
		p += entry->length;
		length -= entry->length;
		if(entry->type == Apic::ProcessorAPIC) {
			Apic::ProcessorAPICEntry *e = (Apic::ProcessorAPICEntry *)entry;
			if(checkFlag(e->flags, BIT(0)) && e->apicID != bspId)
				startUpAp(e->apicID);
		} else if(entry->type == Apic::Processorx2APIC && x2apicEnabled) {
			Apic::Processorx2APICEntry *e = (Apic::Processorx2APICEntry *)entry;
			if(checkFlag(e->flags, BIT(0)))
				startUpAp(e->apicID);
		}
	}
}

uint32_t activeCores() {
	return __activeCores;
}

}	 // namespace zero::Arch::SMP