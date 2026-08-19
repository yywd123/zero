#include <kernel/device.h>
#include <kernel/string_alloc.h>

#include <kernel/log.h>

#include <mm/kmalloc.h>

#include <utils/list.h>
#include <utils/string.h>

int device_init(device_t *dev, const char *name, bus_t *bus) {
	if(!dev || !name) return -EINVAL;

	dev->name = kernel_strdup(name);
	if(!dev->name) return -ENOMEM;
	dev->bus = bus;
	dev->parent = NULL;
	dev->acpi_node = NULL;
	dev->dump_bus_details = NULL;
	dev->dump_firmware_details = NULL;
	dev->resources = NULL;
	dev->nr_resources = 0;
	dev->irq = 0;
	dev->irq_valid = false;
	list_init(&dev->bus_node);
	list_init(&dev->class_node);
	list_init(&dev->sibling);
	list_init(&dev->children);
	return 0;
}

void device_deinit(device_t *dev) {
	if(!dev) return;
	if(dev->resources) kfree(dev->resources);
	if(dev->name) kfree((void *)dev->name);
	dev->resources = NULL;
	dev->nr_resources = 0;
	dev->name = NULL;
}

#ifdef ZERO_HOST_TEST
void device_test_invoke_dump_details(const device_t *dev) {
	if(!dev) return;
	if(dev->dump_bus_details) dev->dump_bus_details(dev);
	if(dev->dump_firmware_details) dev->dump_firmware_details(dev);
}
#endif
