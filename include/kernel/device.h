#pragma once

#include <utils/list.h>
#include <kernel/device_resource.h>

struct uacpi_namespace_node;
struct device;
typedef void (*device_dump_details_t)(const struct device *dev);

typedef struct bus {
  const char *name;
  list_node_t devices;
} bus_t;

typedef struct device {
  const char *name;

  list_node_t bus_node;
  list_node_t class_node;

	list_node_t sibling;
  list_node_t children;
  struct device *parent;

	bus_t *bus;
  struct uacpi_namespace_node *acpi_node;
	device_dump_details_t dump_bus_details;
	device_dump_details_t dump_firmware_details;

  struct resource *resources;
  int nr_resources;
  int irq;
  bool irq_valid;
} device_t;

/* 初始化并复制 name；字符串分配失败返回 -ENOMEM，dev 不会被发布。 */
int device_init(device_t *dev, const char *name, bus_t *bus);
void device_deinit(device_t *dev);
void device_dump_tree(device_t *root);
#ifdef ZERO_HOST_TEST
void device_test_invoke_dump_details(const device_t *dev);
#endif
