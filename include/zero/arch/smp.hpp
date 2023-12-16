#pragma once

#include <drivers/acpi/acpi.hpp>

namespace zero::Arch::SMP {

constexpr uint16_t apBootstrap = 0x8000;

void startUpAllAps(Drivers::Acpi::Madt *table);

uint32_t activeCores();

}	 // namespace zero::Arch::SMP