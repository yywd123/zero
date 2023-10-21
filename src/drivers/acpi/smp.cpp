#include <drivers/acpi/smp.hpp>
#include <drivers/acpi/apic.hpp>
#include <drivers/acpi/hpet.hpp>

#include <utils/logger.hpp>

constexpr uintptr_t apBootAddress = 0x8000;
#define isApStarted ((bool *)0x7c00)

extern "C" uint8_t __apBootstrap_start, __apBootstrap_end;

namespace zero::Drivers::Acpi::SMP {
static uint8_t bspCoreId = 0;
static uint8_t coreIdList[256] = {0};
static uint64_t totalCoreCount = 0;
static bool allCoreUp = false;

static void parseMadt(Madt *table) {
	uint8_t coreIndex = 0;
	uint8_t *p = table->data;
	uint32_t length = table->header.length - sizeof(Acpi::Madt);
	while(length != 0) {
		Apic::MadtEntry *entry = (Apic::MadtEntry *)p;
		p += entry->length;
		length -= entry->length;
		if(entry->type == Apic::ProcessorAPIC) {
			Apic::ProcessorAPICEntry *e = (Apic::ProcessorAPICEntry *)entry;
			if(checkFlag(e->flags, BIT(0))) {
				coreIdList[totalCoreCount++] = e->apicID;
			}
		}
	}
}

void loadProcessorsInfo(Madt *table) {
	parseMadt(table);
	ASM("mov $1, %%eax\n\t"
			"cpuid\n\t"
			"shrl $24, %%ebx"
			: "=b"(bspCoreId));

	Logger::log(LogLevel::DEBUG, "smp: detected @ cores, bsp apic id is @", (int)totalCoreCount, bspCoreId);
}

void startOtherCores() {
	if(allCoreUp) {
		Logger::log(LogLevel::FATAL, "@ called twice", __PRETTY_FUNCTION__);
		while(true)
			;
	}

	__builtin_memcpy((void *)apBootAddress, &__apBootstrap_start, &__apBootstrap_end - &__apBootstrap_start);

	*isApStarted = false;

	___iter(uint32_t, coreId, totalCoreCount) {
		if(coreId == bspCoreId) continue;

		Logger::log(LogLevel::DEBUG, "smp: starting up core @", coreId);

		Apic::writeLApic(0x280, 0);
		Apic::sendLApicIpi(coreId, 0x500);
		Hpet::sleep(10, TimeUnit::MICROSECONDS);

		_iter(2) {
			Apic::writeLApic(0x280, 0);
			Apic::sendLApicIpi(coreId, 0x600 | (apBootAddress >> 12));
			Hpet::sleep(200, TimeUnit::MICROSECONDS);
		}

		while(!*isApStarted)
			;
		*isApStarted = false;
	}

	allCoreUp = true;

	Logger::log(LogLevel::DEBUG, "smp: all ap(s) are up", (int)*isApStarted);
}

}	 // namespace zero::Drivers::Acpi::SMP