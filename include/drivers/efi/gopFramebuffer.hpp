#pragma once

#include <light-efi/efi.hpp>

namespace zero::Drivers::Efi::GopFb {

void enableIfAvaliable(LightEfi::SystemTable *systemTable);

}	 // namespace zero::Drivers::Efi::GopFb