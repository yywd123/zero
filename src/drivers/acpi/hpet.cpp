#include <drivers/acpi/hpet.hpp>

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

void initialize() {
	auto table = Acpi::getTable<HpetTable>("HPET");
	if(!table) {
		printf("hpet: can't get HPET table from acpi!");
		loop ASM("hlt");
	}
	hpetInfo = (HpetInfo *)table->hpetAddress.address;

	uint32_t counterClockPeriod = hpetInfo->generalCapabilities >> 32;
	hpetPeriod = counterClockPeriod / 1000000;

	hpetInfo->generalConfiguration |= BIT(0);	 //  启用hpet
	__debug printf("hpet: enabled\n");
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
		printf("hpet: not initialized?\n");
		return;
	}
	uint64_t targetTime = hpetInfo->mainCounterValue + (nano / hpetPeriod);
	while(hpetInfo->mainCounterValue < targetTime) ASM("pause");
}

}	 // namespace zero::Drivers::Acpi::Hpet