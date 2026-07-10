#pragma once

typedef enum {
  RESOURCE_NONE,
  RESOURCE_IO,
  RESOURCE_MEM,
  RESOURCE_IRQ,
} resource_type_t;

typedef struct resource {
  resource_type_t type;
  uintptr_t start;
  uintptr_t end;
} resource_t;
