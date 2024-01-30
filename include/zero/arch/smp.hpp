#pragma once

#include <drivers/acpi/acpi.hpp>

namespace zero::Arch::SMP {

#define AP_BOOTSTRAP_ADDR 0x8000

void startUpAllAps();

uint32_t activeCores();

}	 // namespace zero::Arch::SMP