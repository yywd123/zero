#include <mm/memory_slice.h>

#include <mm/kmalloc.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
static memory_slice_test_backend_t test_backend;

void memory_slice_set_test_backend(const memory_slice_test_backend_t *backend) {
	test_backend = backend ? *backend : (memory_slice_test_backend_t){0};
}
#endif

static void *memory_slice_allocate(void) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(sizeof(memory_slice_t));
#endif
	return kmalloc(sizeof(memory_slice_t), 0);
}

static void memory_slice_free(memory_slice_t *slice) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(slice);
		return;
	}
#endif
	kfree(slice);
}

static void memory_slice_release(kobject_t *base) {
	memory_slice_t *slice = container_of(base, memory_slice_t, object);
	if(slice->mapping_count != 0)
		panic("memory_slice: releasing a slice with live mappings");
	kobject_put(&slice->parent->object);
	memory_slice_free(slice);
}

static int memory_slice_parent_range_acquire(memory_object_t *parent,
		size_t offset, size_t length, uint32_t protections) {
#ifdef ZERO_HOST_TEST
	if(test_backend.range_acquire && test_backend.range_release)
		return test_backend.range_acquire(parent, offset, length,
			protections);
#endif
	return memory_object_range_acquire(parent, offset, length, protections);
}

static void memory_slice_parent_range_release(memory_object_t *parent) {
#ifdef ZERO_HOST_TEST
	if(test_backend.range_acquire && test_backend.range_release) {
		test_backend.range_release(parent);
		return;
	}
#endif
	memory_object_range_release(parent);
}

static irq_flags_t memory_slice_parent_lock_acquire(memory_object_t *parent) {
#ifdef ZERO_HOST_TEST
	if(test_backend.parent_lock_acquire && test_backend.parent_lock_release)
		return test_backend.parent_lock_acquire(parent);
#endif
	return ranked_spinlock_acquire(&parent->lock);
}

static void memory_slice_parent_lock_release(memory_object_t *parent,
		irq_flags_t irq_flags) {
#ifdef ZERO_HOST_TEST
	if(test_backend.parent_lock_acquire && test_backend.parent_lock_release) {
		test_backend.parent_lock_release(parent, irq_flags);
		return;
	}
#endif
	ranked_spinlock_release(&parent->lock, irq_flags);
}

int memory_slice_create(memory_object_t *parent, size_t offset, size_t length,
		uint32_t maximum_protections, memory_slice_t **out_slice) {
	if(!out_slice) return -EINVAL;
	*out_slice = NULL;
	if(!parent) return -EINVAL;

	memory_slice_t *slice = memory_slice_allocate();
	if(!slice) return -ENOMEM;

	int ret = memory_slice_parent_range_acquire(parent, offset, length,
		maximum_protections);
	if(ret != 0) {
		memory_slice_free(slice);
		return ret;
	}
	if(!kobject_try_get(&parent->object)) {
		memory_slice_parent_range_release(parent);
		memory_slice_free(slice);
		return -EOBJCLOSED;
	}
	memory_slice_parent_range_release(parent);

	memset(slice, 0, sizeof(*slice));
	kobject_init(&slice->object, KOBJECT_TYPE_MEMORY_SLICE,
		memory_slice_release);
	slice->parent = parent;
	slice->offset = offset;
	slice->length = length;
	slice->maximum_protections = maximum_protections;
	*out_slice = slice;
	return 0;
}

int memory_slice_get_metadata(memory_slice_t *slice,
		memory_slice_metadata_t *out_metadata) {
	if(!slice || !out_metadata) return -EINVAL;
	if(!kobject_try_get_live(&slice->object)) return -EOBJCLOSED;
	out_metadata->offset = slice->offset;
	out_metadata->length = slice->length;
	out_metadata->maximum_protections = slice->maximum_protections;
	kobject_put(&slice->object);
	return 0;
}

int memory_slice_get_parent(memory_slice_t *slice,
		memory_object_t **out_parent) {
	if(!slice || !out_parent) return -EINVAL;
	*out_parent = NULL;
	if(!kobject_try_get_live(&slice->object)) return -EOBJCLOSED;
	if(!kobject_try_get(&slice->parent->object)) {
		kobject_put(&slice->object);
		return -EOBJCLOSED;
	}
	*out_parent = slice->parent;
	kobject_put(&slice->object);
	return 0;
}

int memory_slice_mapping_range_acquire(memory_slice_t *slice,
		uint32_t protections, memory_slice_mapping_range_t *out_range) {
	if(!slice || !out_range) return -EINVAL;
	memset(out_range, 0, sizeof(*out_range));
	if(!kobject_try_get_live(&slice->object)) return -EOBJCLOSED;
	if(protections & ~(MEMORY_PROT_READ | MEMORY_PROT_WRITE
			| MEMORY_PROT_EXEC) || !(protections & MEMORY_PROT_READ)) {
		kobject_put(&slice->object);
		return -EINVAL;
	}
	if((protections & MEMORY_PROT_WRITE)
			&& (protections & MEMORY_PROT_EXEC)) {
		kobject_put(&slice->object);
		return -EPERM;
	}
	if(protections & ~slice->maximum_protections) {
		kobject_put(&slice->object);
		return -EPERM;
	}

	int ret = memory_slice_parent_range_acquire(slice->parent, slice->offset,
		slice->length, protections);
	if(ret != 0) {
		kobject_put(&slice->object);
		return ret;
	}
	out_range->slice = slice;
	out_range->parent = slice->parent;
	out_range->parent_offset = slice->offset;
	out_range->length = slice->length;
	out_range->page_count = slice->length >> MEM_4KSHIFT;
	out_range->protections = protections;
	return 0;
}

void memory_slice_mapping_range_release(memory_slice_mapping_range_t *range) {
	if(!range || !range->slice || !range->parent) return;
	memory_slice_parent_range_release(range->parent);
	memory_slice_put(range->slice);
	memset(range, 0, sizeof(*range));
}

int memory_slice_map_fixed(address_space_t *address_space,
		memory_slice_t *slice, uintptr_t vaddr, uint32_t protections) {
	if(!slice) return -EINVAL;
	if(!kobject_try_get_live(&slice->object)) return -EOBJCLOSED;
	int ret;
	if(protections & ~slice->maximum_protections) {
		ret = -EPERM;
	} else {
		ret = memory_object_map_range_fixed(address_space, slice->parent,
			slice, slice->offset, slice->length >> MEM_4KSHIFT, vaddr,
			protections);
	}
	kobject_put(&slice->object);
	return ret;
}

int memory_slice_protect_in(memory_slice_t *slice,
		address_space_t *address_space, uint32_t protections) {
	if(!slice) return -EINVAL;
	if(!kobject_try_get_live(&slice->object)) return -EOBJCLOSED;
	int ret;
	if(protections & ~slice->maximum_protections) {
		ret = -EPERM;
	} else {
		ret = memory_object_protect_range_in(slice->parent, slice,
			address_space, protections);
	}
	kobject_put(&slice->object);
	return ret;
}

int memory_slice_unmap_in(memory_slice_t *slice,
		address_space_t *address_space) {
	if(!slice) return -EINVAL;
	if(!kobject_try_get_live(&slice->object)) return -EOBJCLOSED;
	int ret = memory_object_unmap_range_in(slice->parent, slice,
		address_space);
	kobject_put(&slice->object);
	return ret;
}

void memory_slice_put(memory_slice_t *slice) {
	if(!slice) return;
	kobject_put(&slice->object);
}

int memory_slice_destroy(memory_slice_t *slice) {
	if(!slice) return -EINVAL;
	irq_flags_t irq_flags = memory_slice_parent_lock_acquire(slice->parent);
	if(slice->mapping_count != 0) {
		memory_slice_parent_lock_release(slice->parent, irq_flags);
		return -EBUSY;
	}
	int ret = kobject_begin_close(&slice->object);
	memory_slice_parent_lock_release(slice->parent, irq_flags);
	if(ret != 0) return ret;
	memory_slice_put(slice);
	return 0;
}
