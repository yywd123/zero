#pragma once

#include <drivers/acpi/acpi.hpp>

#include <utils/timeunit.hpp>

namespace zero::Drivers::Acpi::Hpet {

void initialize(Acpi::HpetTable *hpet);

uint64_t nanoTime();

uint64_t rawTime();

uint64_t getPeriod();

void sleep(uint64_t nano);

static inline void
sleep(uint64_t time, TimeUnit::Unit unit) {
	sleep(TimeUnit::convert(unit, time, TimeUnit::NANOSECONDS));
}

}	 // namespace zero::Drivers::Acpi::Hpet