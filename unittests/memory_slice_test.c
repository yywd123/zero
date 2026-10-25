#include <string.h>
#include <stdlib.h>

#include <mm/memory_slice.h>

#include "test.h"
#include "memory_object_fixture.h"

static size_t released_parents;

void *memory_slice_host_allocate(size_t size) {
	return malloc(size);
}

void memory_slice_host_free(void *allocation) {
	free(allocation);
}

int memory_slice_host_range_acquire(memory_object_t *object, size_t offset,
		size_t length, uint32_t protections) {
	if(!object || !kobject_try_get_live(&object->object)) return -EOBJCLOSED;
	int ret = memory_object_range_validate_locked(object, offset, length,
		protections);
	if(ret != 0) {
		kobject_put(&object->object);
		return ret;
	}
	object->active_operations++;
	return 0;
}

void memory_slice_host_range_release(memory_object_t *object) {
	if(object->active_operations == 0) abort();
	object->active_operations--;
	kobject_put(&object->object);
}

irq_flags_t memory_slice_host_parent_lock_acquire(memory_object_t *parent) {
	(void)parent;
	return 0;
}

void memory_slice_host_parent_lock_release(memory_object_t *parent,
		irq_flags_t irq_flags) {
	(void)parent;
	(void)irq_flags;
}

static void test_parent_release(kobject_t *base) {
	(void)base;
	released_parents++;
}

static void init_parent(memory_object_t *parent, size_t size,
		uint8_t *page_seals, bool committed) {
	memset(parent, 0, sizeof(*parent));
	kobject_init(&parent->object, KOBJECT_TYPE_MEMORY_OBJECT,
		test_parent_release);
	ranked_spinlock_init(&parent->lock, LOCK_RANK_MEMORY_OBJECT,
		"memory_slice_test_parent");
	list_init(&parent->mappings);
	parent->size = size;
	memory_object_test_seed_flat(parent, NULL, page_seals,
		(size + MEM_4KMASK) >> MEM_4KSHIFT);
	if(!committed) {
		parent->committed = false;
		parent->nr_extents = 0;
	}
}

bool memory_slice_test(void) {
	const memory_slice_test_backend_t backend = {
		.allocate = memory_slice_host_allocate,
		.free = memory_slice_host_free,
		.range_acquire = memory_slice_host_range_acquire,
		.range_release = memory_slice_host_range_release,
		.parent_lock_acquire = memory_slice_host_parent_lock_acquire,
		.parent_lock_release = memory_slice_host_parent_lock_release,
	};
	memory_slice_set_test_backend(&backend);
	released_parents = 0;
	uint8_t seals[4] = {0};
	memory_object_t parent;
	init_parent(&parent, sizeof(seals) * MEM_4K, seals, true);

	memory_slice_t *slice = NULL;
	TEST_CHECK(memory_slice_create(NULL, 0, MEM_4K, MEMORY_PROT_READ,
		&slice) == -EINVAL);
	TEST_CHECK(memory_slice_create(&parent, 1, MEM_4K, MEMORY_PROT_READ,
		&slice) == -EINVAL);
	TEST_CHECK(memory_slice_create(&parent, 0, 0, MEMORY_PROT_READ,
		&slice) == -EINVAL);
	TEST_CHECK(memory_slice_create(&parent, 3 * MEM_4K, 2 * MEM_4K,
		MEMORY_PROT_READ, &slice) == -ERANGE);
	TEST_CHECK(memory_slice_create(&parent, 0, MEM_4K, MEMORY_PROT_WRITE,
		&slice) == -EINVAL);
	TEST_CHECK(memory_slice_create(&parent, 0, MEM_4K,
		MEMORY_PROT_READ | MEMORY_PROT_WRITE | MEMORY_PROT_EXEC,
		&slice) == -EPERM);

	parent.committed = false;
	TEST_CHECK(memory_slice_create(&parent, 0, MEM_4K, MEMORY_PROT_READ,
		&slice) == -EFAULT);
	parent.committed = true;
	seals[1] = MEMORY_SEAL_NO_WRITE;
	parent.inline_seals[1] = MEMORY_SEAL_NO_WRITE;
	TEST_CHECK(memory_slice_create(&parent, MEM_4K, MEM_4K,
		MEMORY_PROT_READ | MEMORY_PROT_WRITE, &slice) == -EPERM);
	TEST_CHECK(memory_slice_create(&parent, 0, MEM_4K,
		MEMORY_PROT_READ | MEMORY_PROT_WRITE, &slice) == 0);
	TEST_CHECK(slice != NULL);
	TEST_CHECK(slice->object.type == KOBJECT_TYPE_MEMORY_SLICE);

	memory_slice_metadata_t metadata = {0};
	TEST_CHECK(memory_slice_get_metadata(slice, &metadata) == 0);
	TEST_CHECK(metadata.offset == 0);
	TEST_CHECK(metadata.length == MEM_4K);
	TEST_CHECK(metadata.maximum_protections
		== (MEMORY_PROT_READ | MEMORY_PROT_WRITE));

	memory_object_t *retained_parent = NULL;
	TEST_CHECK(memory_slice_get_parent(slice, &retained_parent) == 0);
	TEST_CHECK(retained_parent == &parent);
	kobject_put(&retained_parent->object);

	memory_slice_mapping_range_t range;
	TEST_CHECK(memory_slice_mapping_range_acquire(slice,
		MEMORY_PROT_READ | MEMORY_PROT_EXEC, &range) == -EPERM);
	TEST_CHECK(memory_slice_mapping_range_acquire(slice,
		MEMORY_PROT_READ, &range) == 0);
	TEST_CHECK(range.parent == &parent);
	TEST_CHECK(range.parent_offset == 0);
	TEST_CHECK(range.length == MEM_4K);
	TEST_CHECK(range.page_count == 1);
	TEST_CHECK(parent.active_operations == 1);
	memory_slice_mapping_range_release(&range);
	TEST_CHECK(parent.active_operations == 0);
	TEST_CHECK(range.slice == NULL && range.parent == NULL);

	memory_slice_t *offset_slice = NULL;
	TEST_CHECK(memory_slice_create(&parent, 2 * MEM_4K, 2 * MEM_4K,
		MEMORY_PROT_READ, &offset_slice) == 0);
	TEST_CHECK(memory_slice_mapping_range_acquire(offset_slice,
		MEMORY_PROT_READ, &range) == 0);
	TEST_CHECK(range.slice == offset_slice);
	TEST_CHECK(range.parent_offset == 2 * MEM_4K);
	TEST_CHECK(range.length == 2 * MEM_4K);
	TEST_CHECK(range.page_count == 2);
	memory_slice_mapping_range_release(&range);
	offset_slice->mapping_count = 1;
	TEST_CHECK(memory_slice_destroy(offset_slice) == -EBUSY);
	offset_slice->mapping_count = 0;
	TEST_CHECK(memory_slice_destroy(offset_slice) == 0);

	/* Releasing the original parent owner does not invalidate the slice ref. */
	kobject_put(&parent.object);
	TEST_CHECK(released_parents == 0);
	TEST_CHECK(memory_slice_get_metadata(slice, &metadata) == 0);

	TEST_CHECK(kobject_try_get(&slice->object));
	TEST_CHECK(memory_slice_destroy(slice) == 0);
	TEST_CHECK(memory_slice_get_metadata(slice, &metadata) == -EOBJCLOSED);
	TEST_CHECK(memory_slice_destroy(slice) == -EOBJCLOSED);
	TEST_CHECK(released_parents == 0);
	memory_slice_put(slice);
	TEST_CHECK(released_parents == 1);

	uint8_t exec_seals[1] = {MEMORY_SEAL_EXEC_FINAL};
	memory_object_t exec_parent;
	init_parent(&exec_parent, MEM_4K, exec_seals, true);
	TEST_CHECK(memory_slice_create(&exec_parent, 0, MEM_4K,
		MEMORY_PROT_READ | MEMORY_PROT_EXEC, &slice) == 0);
	TEST_CHECK(memory_slice_destroy(slice) == 0);
	kobject_put(&exec_parent.object);
	TEST_CHECK(released_parents == 2);

	memory_slice_set_test_backend(NULL);
	return true;
}
