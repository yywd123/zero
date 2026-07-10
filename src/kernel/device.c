#include <kernel/device.h>

#include <kernel/log.h>

#include <drv/pci.h>

#include <utils/list.h>
#include <utils/string.h>

#include <uacpi/utilities.h>
#include <uacpi/uacpi.h>

void device_init(device_t *dev, const char *name, bus_t *bus) {
	dev->name = strdup(name);
	dev->bus = bus;
	dev->parent = NULL;
	dev->driver = NULL;
	dev->driver_data = NULL;
	dev->acpi_node = NULL;
	dev->resources = NULL;
	dev->nr_resources = 0;
	dev->irq = 0;

	list_init(&dev->bus_node);
	list_init(&dev->class_node);
	list_init(&dev->sibling);
	list_init(&dev->children);
}

static void dump_device(device_t *dev, int depth, bool last) {
	for(int i = 0; i < depth; i++)
		printk(i == depth - 1 ? (last ? "  └─ " : "  ├─ ") : "  │  ");

	printk("%s [%s]", dev->name, dev->bus ? dev->bus->name : "?");

	if(dev->bus && strcmp(dev->bus->name, "pci") == 0) {
		pci_device_t *pci = container_of(dev, pci_device_t, meta);
		printk(" %02x:%02x.%x %04x:%04x",
									pci->bus,
									pci->dev,
									pci->func,
									pci->vendor_id,
									pci->device_id);
		if(PCI_HEADER_TYPE(pci->header_type) == PCI_HEADER_TYPE_BRIDGE)
			printk(" BRIDGE");
	}

	if(dev->acpi_node) {
		uacpi_namespace_node_info *info = NULL;
		if(uacpi_get_namespace_node_info(dev->acpi_node, &info)
			 == UACPI_STATUS_OK) {
			if(info->flags & UACPI_NS_NODE_INFO_HAS_HID && info->hid.value)
				printk(" hid=%s", info->hid.value);
      if(info->flags & UACPI_NS_NODE_INFO_HAS_CID && info->cid.num_ids) {
        printk(" cid=[");
        for (size_t i = 0; i < info->cid.num_ids; ++i) {
          if (i != 0) printk(",");

          printk("%s", info->cid.ids[i].value);
        }
        printk("]");
      }
			uacpi_free_namespace_node_info(info);
		}
	}

	if(dev->nr_resources > 0) printk(" nr_resources=%d", dev->nr_resources);

	if(dev->driver) printk(" drv=%s ", dev->driver->name);

	printk("\n");

	list_node_t *pos;
	int i = 0, n = list_length(&dev->children);
	list_for_each(pos, &dev->children) {
		device_t *child = container_of(pos, device_t, sibling);
		dump_device(child, depth + 1, ++i == n);
	}
}

void device_dump_tree(device_t *root) {
	printk("device tree:\n");
	if (root) dump_device(root, 0, true);
}
