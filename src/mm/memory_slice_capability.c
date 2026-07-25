#include <mm/memory_slice_capability.h>

#include <kernel/syscall_descriptor.h>

static int memory_slice_descriptor_validate(
		const syscall_memory_slice_create_descriptor_t *descriptor) {
	if(!descriptor) return -EINVAL;
	if(descriptor->size < SYSCALL_MEMORY_SLICE_CREATE_DESCRIPTOR_V1_SIZE)
		return -EINVAL;
	if(descriptor->size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(descriptor->version != SYSCALL_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if(descriptor->flags != 0 || descriptor->reserved0 != 0) return -EINVAL;
	return 0;
}

int memory_slice_capability_create(process_t *process,
		cap_handle_t parent_handle, size_t offset, size_t length,
		uint32_t maximum_protections, uint64_t rights, uint32_t flags,
		cap_handle_t *out_handle) {
	if(!process || !out_handle) return -EINVAL;
	*out_handle = CAP_HANDLE_INVALID;
	if(rights == 0 || (rights & ~CAP_RIGHT_MEMORY_SLICE_ALL)) return -EINVAL;
	if(flags & ~CAP_ENTRY_FLAGS_MASK) return -EINVAL;

	kobject_t *base = NULL;
	int ret = capability_lookup_attenuated(&process->capabilities, parent_handle,
		KOBJECT_TYPE_MEMORY_OBJECT,
		CAP_RIGHT_MEMORY_CREATE_SLICE | rights, flags, &base);
	if(ret != 0) return ret;

	memory_object_t *parent = container_of(base, memory_object_t, object);
	memory_slice_t *slice = NULL;
	ret = memory_slice_create(parent, offset, length, maximum_protections,
		&slice);
	if(ret == 0) ret = capability_install(&process->capabilities,
		&slice->object, rights, flags, out_handle);
	if(slice) memory_slice_put(slice);
	kobject_put(base);
	return ret;
}

int memory_slice_capability_create_descriptor(process_t *process,
		const syscall_memory_slice_create_descriptor_t *descriptor,
		cap_handle_t *out_handle) {
	if(out_handle) *out_handle = CAP_HANDLE_INVALID;
	int ret = memory_slice_descriptor_validate(descriptor);
	if(ret != 0) return ret;
	if(descriptor->offset > SIZE_MAX || descriptor->length > SIZE_MAX)
		return -ERANGE;
	return memory_slice_capability_create(process,
		(cap_handle_t)descriptor->parent_memory, (size_t)descriptor->offset,
		(size_t)descriptor->length, descriptor->maximum_protections,
		descriptor->rights, descriptor->capability_flags, out_handle);
}

int64_t memory_slice_capability_create_syscall(process_t *process,
		uintptr_t user_descriptor) {
	syscall_memory_slice_create_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_MEMORY_SLICE_CREATE_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	cap_handle_t result = CAP_HANDLE_INVALID;
	ret = memory_slice_capability_create_descriptor(process, &descriptor,
		&result);
	return ret == 0 ? (int64_t)result : ret;
}
