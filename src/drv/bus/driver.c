#include <drv/driver.h>
#include <drv/platform.h>
#include <drv/pci.h>

#include <utils/debug.h>
#include <utils/list.h>
#include <utils/string.h>

extern driver_t *__builtin_drivers_begin[];
extern driver_t *__builtin_drivers_end[];

static bus_t *find_bus(const char *name) {
	if (strcmp(name, "pci") == 0)
		return &g_pci_bus;
	if (strcmp(name, "platform") == 0)
		return &g_platform_bus;
	return NULL;
}

void driver_register(driver_t *drv) {
	bus_t *bus = find_bus(drv->bus_name);
	if (!bus) {
		debug_msg("driver: unknown bus '%s' for driver '%s'",
		          drv->bus_name, drv->name);
		return;
	}

	list_init(&drv->node);
	list_append(&bus->drivers, &drv->node);

	debug_msg("driver: registered '%s' on '%s'", drv->name, bus->name);
}

void driver_init_all() {
	int nr_drivers = __builtin_drivers_end - __builtin_drivers_begin;

	for (int i = 0; i < nr_drivers; i++)
		driver_register(__builtin_drivers_begin[i]);

	bus_t *buses[] = { &g_platform_bus, &g_pci_bus, NULL };

	for (int b = 0; buses[b]; b++) {
		bus_t *bus = buses[b];
		int nr_matched = 0;

		list_node_t *dev_pos;
		list_for_each(dev_pos, &bus->devices) {
			device_t *dev = container_of(dev_pos, device_t, bus_node);

			if (dev->driver)
				continue;

			list_node_t *drv_pos;
			list_for_each(drv_pos, &bus->drivers) {
				driver_t *drv = container_of(drv_pos, driver_t, node);

				if (bus->match && bus->match(dev, drv)) {
					dev->driver = drv;
					nr_matched++;
					break;
				}
			}
		}

		debug_msg("driver: %d/%d devices matched on '%s'",
		          nr_matched, list_length(&bus->devices), bus->name);
	}
}
