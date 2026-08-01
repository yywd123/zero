#pragma once

#include <stddef.h>
#include <stdint.h>

struct memory_object;
struct process;

struct memory_object *integration_test_load_flat_guest_image(
	struct process *process, const void *image, size_t image_size,
	uintptr_t virtual_address);
