#include <drivers/acpi/hpet.hpp>

#include <utils/logger.hpp>

namespace zero::Drivers::Acpi::Hpet {

typedef struct {
	uint64_t configurationAndCapability;
	uint64_t comparatorValue;
	uint64_t fsbInterruptRoute;
	uint64_t unused;
} __packed HpetTimer;

typedef struct {
	uint64_t generalCapabilities;
	uint64_t reserved0;
	uint64_t generalConfiguration;
	uint64_t reserved1;
	uint64_t generalIntrruptStatus;
	uint8_t reserved3[0xc8];
	uint64_t mainCounterValue;
	uint64_t reserved4;
	HpetTimer timers[0];
} __packed HpetInfo;

static HpetInfo *hpetInfo = nullptr;
static uint64_t hpetPeriod = 0;

void initialize(HpetTable *hpet) {
	hpetInfo = (HpetInfo *)hpet->hpetAddress.address;

	uint32_t counterClockPeriod = hpetInfo->generalCapabilities >> 32;
	hpetPeriod = counterClockPeriod / 1000000;

	hpetInfo->generalConfiguration |= BIT(0);	 //  启用hpet
	Logger::log(LogLevel::DEBUG, "acpi: hpet enabled");
}

uint64_t
nanoTime() {
	return hpetInfo->mainCounterValue * hpetPeriod;
}

uint64_t
rawTime() {
	return hpetInfo->mainCounterValue;
}

uint64_t
getPeriod() {
	return hpetPeriod;
}

void sleep(uint64_t nano) {
	if(!hpetInfo) {
		Logger::log(LogLevel::FATAL, "hpet not present or not initialized");
		while(1)
			;
	}
	uint64_t targetTime = nanoTime() + nano;
	while(nanoTime() < targetTime) ASM("pause");
}

}	 // namespace zero::Drivers::Acpi::Hpet