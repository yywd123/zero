#include <drv/platform.h>

#include <mm/kmalloc.h>

#include <utils/string.h>
#include <utils/list.h>

#include <uacpi/utilities.h>
#include <uacpi/uacpi.h>

bus_t g_platform_bus = {
  .name = "platform",
};

void platform_bus_init() {
  list_init(&g_platform_bus.devices);
}

platform_device_t *platform_device_register(const char *name,
																						device_t *parent) {
	platform_device_t *dev = kmalloc(sizeof(platform_device_t), 0);
	if(!dev) return NULL;

	if(device_init(&dev->meta, name, &g_platform_bus) != 0) {
		kfree(dev);
		return NULL;
	}
	dev->meta.parent = parent;

	if(parent) list_append(&parent->children, &dev->meta.sibling);
	list_append(&g_platform_bus.devices, &dev->meta.bus_node);

	return dev;
}
