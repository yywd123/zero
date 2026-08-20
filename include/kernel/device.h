#pragma once

#include <utils/list.h>

typedef struct bus {
  list_node_t devices;
} bus_t;

typedef struct device {
  list_node_t bus_node;
  struct device *parent;
} device_t;
