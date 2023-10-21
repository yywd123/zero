#pragma once

#include <drivers/acpi/acpi.hpp>

namespace zero::Drivers::Acpi::SMP {

void loadProcessorsInfo(Madt *table);

void startOtherCores();

}	 // namespace zero::Drivers::Acpi::SMP