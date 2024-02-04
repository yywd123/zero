#pragma once

#include <light-efi/efi.hpp>

namespace zero::Drivers::Efi::GOP {

void enableIfAvaliable(LightEfi::SystemTable *systemTable);

void allocateBackbuffer();
void freeBackbuffer();

}	 // namespace zero::Drivers::Efi::GOP