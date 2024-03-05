#include <drivers/acpi/acpi.hpp>

namespace zero::Drivers::Acpi {

static Xsdt *xsdt = nullptr;
static Rsdt *rsdt = nullptr;
static uint64_t acpiTableCount = 0;

static void *
matchTable(const char *name, index_t index) {
	void *table = nullptr;
	if(xsdt)
		table = (void *)xsdt->entries[index];
	else
		table = (void *)(uintptr_t)rsdt->entries[index];

	return __builtin_memcmp(table, name, 4) == 0 ? table : nullptr;
}

void *__getTable(const char *name) {
	void *table = nullptr;
	_iter(acpiTableCount) {
		if((table = matchTable(name, i)) != nullptr) return table;
	}

	return nullptr;
}

// static void parseTable(TableHeader *table) {
// 	showSignature(table->signature);
// 	if(compareSignature(table->signature, "HPET")) {
// 		Hpet::initialize((Acpi::HpetTable *)table);
// 	} else if(compareSignature(table->signature, "APIC")) {
// 		Apic::initialize((Acpi::Madt *)table);
// 		Arch::SMP::setMadt((Acpi::Madt *)table);
// 	}
// }

void initialize(LightEfi::ConfigurationTables tables) {
	Rsdp *rsdp = nullptr;
	Guid guid;
	if((rsdp = tables.findTable<Rsdp>(guid.fromString("8868e871-e4f1-11d3-bc22-0080c73c8881"))) == nullptr) {
		rsdp = tables.findTable<Rsdp>(guid.fromString("eb9d2d30-2d88-11d3-9a16-0090273fc14d"));
	}

	if(__builtin_memcmp(rsdp, "RSD PTR ", 8) != 0) {
		klogf("can't find acpi rsdp");
		loop ASM("hlt");
	}

	klogd("acpi: revision=%d", rsdp->revision);

	if(rsdp->revision >= 2) {
		xsdt = (Xsdt *)rsdp->xsdtAddress;
	}
	rsdt = (Rsdt *)(uintptr_t)rsdp->rsdtAddress;

	if(xsdt) {
		acpiTableCount = (xsdt->header.length - sizeof(TableHeader)) / sizeof(uintptr_t);
	} else {
		acpiTableCount = (rsdt->header.length - sizeof(TableHeader)) / sizeof(uint32_t);
	}
}

}	 // namespace zero::Drivers::Acpi