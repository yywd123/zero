#include <zero/arch/smp.hpp>
#include <zero/arch/paging.hpp>

#include <drivers/acpi/apic.hpp>
#include <drivers/acpi/hpet.hpp>

#include <utils/logger.hpp>

using namespace Drivers::Acpi;

extern_binary(ap);

static uint32_t _activeCores = 1;

namespace zero::Arch::SMP {

static void apMain() {
	Logger::log(LogLevel::INFO, "smp core");
	loop;
}

static void startUpAp(uint32_t apicId) {
	Logger::log(LogLevel::DEBUG, "starting up core: apicId=@", apicId);
	Apic::sendIpi(apicId, Apic::INTR_INIT | Apic::IPI_ASSERT);
	Apic::sendIpi(apicId, Apic::INTR_INIT);

	_iter(2) {
		Apic::sendIpi(apicId, Apic::INTR_STARTUP | (apBootstrap >> Paging::PAGE_4KSHIFT));
	}
}

void startUpAllAps(Madt *table) {
	__builtin_memcpy((void *)apBootstrap, (const void *)&__ap, sizeof_binary(ap));
	*((uint32_t *)0x7c00) = (uint32_t)(uintptr_t)Arch::Paging::getPageLevelMax();
	*((uintptr_t *)0x7c08) = (uintptr_t)&apMain;
	Logger::log(LogLevel::INFO, "addr=@", *((uintptr_t *)0x7c08));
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
	return _activeCores;
}

}	 // namespace zero::Arch::SMP