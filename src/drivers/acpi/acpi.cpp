#include <drivers/acpi/acpi.hpp>
#include <drivers/acpi/hpet.hpp>
#include <drivers/acpi/apic.hpp>

#include <utils/logger.hpp>

namespace zero::Drivers::Acpi {

static Xsdt *xsdt = nullptr;
static uint64_t acpiTableCount = 0;

static inline bool
compareSignature(uint32_t signature, const char *s) {
	return signature == *(uint32_t *)s;
}

static inline void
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
	}
}

void initialize(LightEfi::ConfigurationTables tables) {
	Rsdp *rsdp = nullptr;
	GUID guid;
	if((rsdp = tables.findTable<Rsdp>(guid.fromString("8868e871-e4f1-11d3-bc22-0080c73c8881"))) == nullptr) {
		Logger::log(LogLevel::FATAL, "can't find acpi 2.0+ rsdp");
		while(true)
			;
	}

	xsdt = (Xsdt *)rsdp->xsdtAddress;
	acpiTableCount = (xsdt->header.length - sizeof(TableHeader)) / sizeof(uintptr_t);
	_iter(acpiTableCount) parseTable((TableHeader *)xsdt->entries[i]);
}

}	 // namespace zero::Drivers::Acpi