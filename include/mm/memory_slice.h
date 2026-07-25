/*
 * Immutable bounded view over a committed memory-object page range.
 *
 * A slice owns a strong parent reference. Its offset, length and maximum
 * protections never change, and no seal/commit/subslice operations exist.
 */
#pragma once

#include <mm/memory_object.h>

typedef struct memory_slice {
	kobject_t object;
	memory_object_t *parent;
	size_t offset;
	size_t length;
	uint32_t maximum_protections;
	/* Protected by parent->lock. */
	size_t mapping_count;
} memory_slice_t;

typedef struct memory_slice_metadata {
	size_t offset;
	size_t length;
	uint32_t maximum_protections;
} memory_slice_metadata_t;

typedef struct memory_slice_mapping_range {
	memory_slice_t *slice;
	memory_object_t *parent;
	size_t parent_offset;
	size_t length;
	size_t page_count;
	uint32_t protections;
} memory_slice_mapping_range_t;

int memory_slice_create(memory_object_t *parent, size_t offset, size_t length,
	uint32_t maximum_protections, memory_slice_t **out_slice);

/* Metadata access only succeeds while the slice is LIVE. */
int memory_slice_get_metadata(memory_slice_t *slice,
	memory_slice_metadata_t *out_metadata);

/* Returns a parent strong reference; the caller releases it with kobject_put(). */
int memory_slice_get_parent(memory_slice_t *slice,
	memory_object_t **out_parent);

/*
 * Validate a future fixed-range mapping and retain both operation guards.
 * Requested protections must be a subset of the immutable maximum. The
 * returned parent_offset/length are the only range a mapper may install.
 */
int memory_slice_mapping_range_acquire(memory_slice_t *slice,
	uint32_t protections, memory_slice_mapping_range_t *out_range);
void memory_slice_mapping_range_release(memory_slice_mapping_range_t *range);

/* Internal fixed-range mapping API; not wired to syscalls yet. */
int memory_slice_map_fixed(address_space_t *address_space,
	memory_slice_t *slice, uintptr_t vaddr, uint32_t protections);
int memory_slice_protect_in(memory_slice_t *slice,
	address_space_t *address_space, uint32_t protections);
int memory_slice_unmap_in(memory_slice_t *slice,
	address_space_t *address_space);

/* Release a retained slice reference. */
void memory_slice_put(memory_slice_t *slice);
/* Close the creator-owned slice reference. */
int memory_slice_destroy(memory_slice_t *slice);

#ifdef ZERO_HOST_TEST
typedef struct memory_slice_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
	int (*range_acquire)(memory_object_t *parent, size_t offset,
		size_t length, uint32_t protections);
	void (*range_release)(memory_object_t *parent);
	irq_flags_t (*parent_lock_acquire)(memory_object_t *parent);
	void (*parent_lock_release)(memory_object_t *parent, irq_flags_t flags);
} memory_slice_test_backend_t;
void memory_slice_set_test_backend(const memory_slice_test_backend_t *backend);
#endif
