#include <drivers/acpi/apic.hpp>
#include <drivers/acpi/smp.hpp>

#include <zero/arch/asmHelper.hpp>

#include <utils/logger.hpp>

#include <cpuid.h>

namespace zero::Drivers::Acpi::Apic {

static uint8_t *ioapicPtr = nullptr;
static uint8_t *lapicPtr = nullptr;

void writeLApic(uint32_t reg, uint32_t value) {
	*(uint32_t *)(lapicPtr + reg) = value;
}

uint32_t
readLApic(uint32_t reg) {
	return *(uint32_t *)(lapicPtr + reg);
}

void writeLApicLVT(LVTIndex index, uint32_t value) {
	writeLApic(0x320 + index * 0x10, value);
}

uint32_t
readLApicLVT(LVTIndex index) {
	return readLApic(0x2f0 + index * 0x10);
}

void maskLApicLVT(LVTIndex index, bool enable) {
	uint32_t value = readLApicLVT(index);
	writeLApicLVT(index, enable ? value & ~BIT(16) : value | BIT(16));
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

void sendLApicIpi(uint32_t dest, uint32_t value) {
	writeLApic(0x310, dest << 24);
	writeLApic(0x300, (Apic::readLApic(0x300) & 0xfff00000) | value);
	while(readLApic(0x300) & BIT(12)) ASM("pause");
}

static void
parseMadt(Acpi::Madt *madt) {
	lapicPtr = (uint8_t *)(uintptr_t)madt->lapicAddr;
	uint8_t *p = madt->data;
	uint32_t length = madt->header.length - sizeof(Acpi::Madt);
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

void initialize(Madt *table) {
	parseMadt(table);

	SMP::loadProcessorsInfo(table);

	//  禁用PIC
	AsmHelper::outb(0x21, 0xff);
	AsmHelper::outb(0xa1, 0xff);

	lvt_iter({
		maskLApicLVT(lvt, false);
	});

	uint64_t apicMsr = AsmHelper::rdmsr(0x1b);

	if(!checkFlag(apicMsr, BIT(11))) {
		//	并不是我偷懒 而是我手动初始化有问题 去掉反而可以
		Logger::log(LogLevel::FATAL, "firmware have not enable apic");
	}

	writeLApic(0xf0, 0x1ff);
}

}	 // namespace zero::Drivers::Acpi::Apic