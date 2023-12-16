#include <drivers/acpi/acpi.hpp>
#include <drivers/acpi/hpet.hpp>
#include <drivers/acpi/apic.hpp>

#include <zero/arch/smp.hpp>

#include <utils/logger.hpp>

namespace zero::Drivers::Acpi {

static Xsdt *xsdt = nullptr;
static uint64_t acpiTableCount = 0;

inline bool
compareSignature(uint32_t signature, const char *s) {
	return signature == *(uint32_t *)s;
}

inline void
showSignature(uint32_t signature) {
	const char buf[5] = {0};
	*((uint32_t *)&buf) = signature;
	Logger::log(LogLevel::DEBUG, "acpi: found table @", buf);
}

static void *
matchTable(const char *name, index_t index) {
	void *table = (void *)xsdt->entries[index];

	return __builtin_memcmp(table, name, 4) == 0 ? table : nullptr;
}

void *
__getTable(const char *name) {
	void *table = nullptr;
	_iter(acpiTableCount) {
		if((table = matchTable(name, i)) != nullptr) return table;
	}

	return nullptr;
}

static void
parseTable(TableHeader *table) {
	showSignature(table->signature);
	if(compareSignature(table->signature, "HPET")) {
		Hpet::initialize((Acpi::HpetTable *)table);
	} else if(compareSignature(table->signature, "APIC")) {
		Apic::initialize((Acpi::Madt *)table);
		Arch::SMP::startUpAllAps((Acpi::Madt *)table);
	}
}

void initialize(LightEfi::ConfigurationTables tables) {
	Rsdp *rsdp = nullptr;
	GUID guid;
	if((rsdp = tables.findTable<Rsdp>(guid.fromString("8868e871-e4f1-11d3-bc22-0080c73c8881"))) == nullptr) {
		rsdp = tables.findTable<Rsdp>(guid.fromString("eb9d2d30-2d88-11d3-9a16-0090273fc14d"));
	}

	if(__builtin_memcmp(rsdp, "RSD PTR ", 8) != 0 || (rsdp->revision < 2)) {
		Logger::log(LogLevel::FATAL, "can't find acpi rsdp 2.0+");
		loop ASM("hlt");
	}

	Logger::log(LogLevel::DEBUG, "acpi: revision @", rsdp->revision);

	xsdt = (Xsdt *)rsdp->xsdtAddress;
	acpiTableCount = (xsdt->header.length - sizeof(TableHeader)) / sizeof(uintptr_t);
	_iter(acpiTableCount) parseTable((TableHeader *)xsdt->entries[i]);
}

}	 // namespace zero::Drivers::Acpi