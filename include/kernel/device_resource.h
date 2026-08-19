#pragma once

#include <stdint.h>

typedef enum resource_type {
	RESOURCE_IO,
	RESOURCE_MEM,
} resource_type_t;

typedef struct resource {
	resource_type_t type;
	uintptr_t start;
	uintptr_t end;
} resource_t;
