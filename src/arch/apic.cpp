#pragma GCC optimize("O0")

#include <zero/arch/apic.hpp>
#include <zero/arch/asm_helpers.hpp>

#include <drivers/acpi/acpi.hpp>
#include <drivers/acpi/hpet.hpp>

#include <cpuid.h>

namespace zero::Arch::Apic {

static uint8_t *ioapicPtr = nullptr;
static uint8_t *lapicPtr = nullptr;
static bool x2apicEnabled = false;

void writeLApic(uint32_t reg, uint64_t value) {
	printf("writeLapic: reg=0x%x, value=0x%lx\n", reg, value);
	if(x2apicEnabled) {
		AsmHelper::wrmsr(0x800 + (reg >> 4), value);
	} else {
		*(uint32_t *)(lapicPtr + reg) = value;
	}
}

uint64_t
readLApic(uint32_t reg) {
	return x2apicEnabled ? AsmHelper::rdmsr(0x800 + (reg >> 4)) : *(uint32_t *)(lapicPtr + reg);
}

void writeLApicLVT(LVTIndex index, uint32_t value) {
	writeLApic(0x320 + index * 0x10, value);
}

uint32_t
readLApicLVT(LVTIndex index) {
	return readLApic(0x320 + index * 0x10);
}

void maskLApicLVT(LVTIndex index, bool enable) {
	uint32_t value = readLApicLVT(index);
	writeLApicLVT(index, enable ? value & ~BIT(16) : value | BIT(16));
}

void setLApicLVTVector(LVTIndex index, uint8_t vector) {
	uint32_t value = readLApicLVT(index);
	writeLApicLVT(index, (value & ~0xff) | vector);
}

void lApicAck() {
	writeLApic(0xb0, 0);
}

void writeIOApic(uint8_t reg, uint32_t value) {
	*(uint32_t *)(ioapicPtr) = reg;
	*(uint32_t *)(ioapicPtr + 0x10) = value;
}

uint32_t
readIOApic(uint8_t reg) {
	*(uint32_t *)(ioapicPtr) = reg;
	return *(uint32_t *)(ioapicPtr + 0x10);
}

void writeIOApicRTE(uint8_t index, uint64_t value) {
	index = index * 2 + 0x10;
	writeIOApic(index, value & 0xffffffff);
	writeIOApic(index + 1, value >> 32);
}

uint64_t
readIOApicRTE(uint8_t index) {
	index = index * 2 + 0x10;
	uint64_t value = 0;
	value = readIOApic(index + 1);
	value <<= 32;
	value |= readIOApic(index);

	return value;
}

void registerIOApicRTE(uint8_t index, uint64_t *entry) {
	writeIOApicRTE(index, *entry);
}

void unregisterIOApicRTE(uint8_t index) {
	writeIOApicRTE(index, BIT(16));
}

void maskIOApicRTE(uint8_t index, bool enable) {
	uint64_t value = readIOApicRTE(index);
	writeIOApicRTE(index, enable ? value & ~BIT(16) : value | BIT(16));
}

void ioApicEdgeAck() {
	lApicAck();
}

void ioApicLevelAck(uint8_t irq) {
	ioApicEdgeAck();
	writeIOApic(0xb0, irq);
}

void sendIpi(uint32_t dest, uint64_t value) {
	if(x2apicEnabled) {
		writeLApic(0x300, (uint64_t)dest << 32 | value);
	} else {
		writeLApic(0x310, dest << 24);
		writeLApic(0x300, (Apic::readLApic(0x300) & 0xfff00000) | value);
	}

	while(readLApic(0x300) & BIT(12)) ASM("pause");
}

bool isX2apicEnabled() {
	return x2apicEnabled;
}

static void
parseMadt(Drivers::Acpi::Madt *madt) {
	lapicPtr = (uint8_t *)(uintptr_t)madt->lapicAddr;
	uint8_t *p = madt->data;
	uint32_t length = madt->header.length - sizeof(Drivers::Acpi::Madt);
	while(length != 0) {
		MadtEntry *entry = (MadtEntry *)p;
		p += entry->length;
		length -= entry->length;
		if(entry->type == IOAPIC) {
			IOAPICEntry *e = (IOAPICEntry *)entry;
			ioapicPtr = (uint8_t *)(uintptr_t)e->ioapicAddress;
		} else if(entry->type == LAPICAddress) {
			LAPICAddressEntry *e = (LAPICAddressEntry *)entry;
			lapicPtr = (uint8_t *)e->lapicAddr;
		}
	}
}

void initialize() {
	auto table = Drivers::Acpi::getTable<Drivers::Acpi::Madt>("APIC");
	if(!table) {
		printf("apic: can't get APIC table from acpi!");
		loop AsmHelper::hlt();
	}

	parseMadt(table);

	//  禁用PIC
	AsmHelper::outb(0x21, 0xff);
	AsmHelper::outb(0xa1, 0xff);

	lvt_iter {
		writeLApicLVT(lvt, 0x10000);
	};

	uint64_t msr = AsmHelper::rdmsr(0x1b);
	msr |= BIT(11);

	uint32_t ecx, tmp;
	__cpuid(1, tmp, tmp, ecx, tmp);
	if(checkFlag(ecx, BIT(21))) msr |= BIT(10);

	AsmHelper::wrmsr(0x1b, msr);

	x2apicEnabled = checkFlag(AsmHelper::rdmsr(0x1b), BIT(10));
	__debug printf("x2apicEnabled=%d\n", x2apicEnabled);

	writeLApic(0xf0, 0x1ff);
}

void apInitialize() {
	uint64_t msr = AsmHelper::rdmsr(0x1b);
	msr |= BIT(11);

	if(x2apicEnabled) msr |= BIT(10);
	AsmHelper::wrmsr(0x1b, msr);
}

void enableTimer() {
	ASM("cli");
	__debug printf("apic: timer frequency is %d microsecond\n", APIC_TIMER_FREQ);
	Apic::writeLApic(0x3e0, 0b1011);	//	除数为1
	Apic::writeLApic(0x380, ~0u);			//	清零计时器

	Drivers::Acpi::Hpet::sleep(APIC_TIMER_FREQ, TimeUnit::MICROSECONDS);

	uint32_t ticks = ~Apic::readLApic(0x390);

	Apic::writeLApicLVT(Timer, 0x20 | BIT(17));	 //	时钟中断将在irq0(0x20)产生
	ASM("sti");
	Apic::writeLApic(0x380, ticks);
}

}	 // namespace zero::Arch::Apic