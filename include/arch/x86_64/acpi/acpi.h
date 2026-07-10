#pragma once

#include <kernel/device.h>

void acpi_init();
void acpi_load_namespace();
void acpi_save_rsdp(uint64_t phys);

extern device_t *g_acpi_root_device;

void acpi_discover_devices();
void acpi_dump_device_tree();