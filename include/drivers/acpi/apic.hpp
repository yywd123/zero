#pragma once

#include <drivers/acpi/acpi.hpp>

#include <utils/timeunit.hpp>

namespace zero::Drivers::Acpi::Apic {

constexpr uint8_t timerFrequency = 1;	 //	毫秒为单位

typedef struct {
	uint8_t type;
	uint8_t length;
} MadtEntry;

typedef struct {
	MadtEntry header;
	uint8_t acpiProcessorID;
	uint8_t apicID;
	uint32_t flags;
} ProcessorAPICEntry;

typedef struct {
	MadtEntry header;
	uint16_t reserved;
	uint32_t apicID;
	uint32_t flags;
	uint32_t acpiProcessorID;
} Processorx2APICEntry;

typedef struct {
	MadtEntry header;
	uint8_t ioapicID;
	uint8_t reserved;
	uint32_t ioapicAddress;
	uint32_t intrBase;
} IOAPICEntry;

typedef struct {
	MadtEntry header;
	uint16_t reserved;
	uintptr_t lapicAddr;
} LAPICAddressEntry;

enum {
	ProcessorAPIC = 0,
	IOAPIC,
	IOAPICIntrruptSource,
	IOAPICNMI,
	LAPICNMI,
	LAPICAddress,
	Processorx2APIC = 9
};

typedef enum {
	Timer = 0,
	ThermalSensor,
	PerformanceMonitoringCounters,
	LINT0,
	LINT1,
	Error
} LVTIndex;

#define lvt_iter(x) \
	for(LVTIndex lvt : {Timer, ThermalSensor, PerformanceMonitoringCounters, LINT0, LINT1, Error}) x

void registerIOApicRTE(uint8_t index, uint64_t *entry);

void unregisterIOApicRTE(uint8_t index);

typedef struct IOApicRTE {
	uint8_t vector;
	uint8_t deliverMode : 3;
	uint8_t destinationMode : 1;
	uint8_t deliverStatus : 1;
	uint8_t polarity : 1;
	uint8_t irr : 1;
	uint8_t triggerMode : 1;
	uint8_t interruptMask : 1;
	uint16_t reserved0 : 15;

	union {
		struct {
			uint32_t reserved1 : 24;
			uint8_t physicalDestination : 4;
			uint8_t reserved2;
		} physical;

		struct {
			uint32_t reserved1 : 24;
			uint8_t logicalDestination;
		} logical;
	} destination;

	IOApicRTE(uint8_t irq) {
		__builtin_memset(this, 0, sizeof(*this));
		this->vector = irq;
	}

	void
	apply(uint8_t index) {
		Apic::registerIOApicRTE(index, (uint64_t *)this);
	}
} IOApicRTE;

void initialize(Madt *table);

void writeLApic(uint32_t reg, uint32_t value);
uint32_t readLApic(uint32_t reg);
void lApicAck();

void writeLApicLVT(LVTIndex index, uint32_t value);
uint32_t readLApicLVT(LVTIndex index);
void maskLApicLVT(LVTIndex index, bool enable);
void setLApicLVTVector(LVTIndex index, uint8_t vector);

void writeIOApic(uint8_t reg, uint32_t value);
uint32_t readIOApic(uint8_t reg);
void ioApicEdgeAck();
void ioApicLevelAck(uint8_t irq);

void writeIOApicRTE(uint8_t index, uint64_t value);
uint64_t readIOApicRTE(uint8_t index);
void maskIOApicRTE(uint8_t index, bool enable);

void sendLApicIpi(uint32_t dest, uint32_t value);

void enableTimer();

}	 // namespace zero::Drivers::Acpi::Apic