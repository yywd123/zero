#pragma once

#include <utils/list.h>
#include <mm/resource.h>

struct uacpi_namespace_node;
struct device;

typedef struct driver {
  const char *name;
  const char *bus_name;
  void *id_table;
  int (*probe)(struct device *dev);
  list_node_t node;
} driver_t;

typedef struct bus {
  const char *name;
  list_node_t devices;
  list_node_t drivers;
  int (*match)(struct device *dev, driver_t *drv);
} bus_t;

typedef struct device {
  const char *name;

  list_node_t bus_node;
  list_node_t class_node;

	list_node_t sibling;
  list_node_t children;
  struct device *parent;
	
	bus_t *bus;
  driver_t *driver;

  void *driver_data;

  struct uacpi_namespace_node *acpi_node;

  struct resource *resources;
  int nr_resources;
  int irq;
} device_t;

void device_init(device_t *dev, const char *name, bus_t *bus);
void device_dump_tree(device_t *root);