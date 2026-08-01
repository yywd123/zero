#include <kernel/memory_capability.h>

static int memory_capability_process_accepts_install(process_t *process) {
	if(!process) return -EINVAL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t state = process_state_load(process);
	bool accepts = state == PROCESS_INERT || state == PROCESS_ACTIVE;
	ranked_spinlock_release(&process->state_lock, irq_flags);
	return accepts ? 0 : -EPERM;
}

static int memory_capability_lookup(process_t *process, cap_handle_t handle,
	uint64_t rights, memory_object_t **out_object) {
	if(!process || !out_object) return -EINVAL;
	*out_object = NULL;
	kobject_t *base;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_MEMORY_OBJECT, rights, &base);
	if(ret != 0) return ret;
	*out_object = container_of(base, memory_object_t, object);
	return 0;
}

static int memory_mapping_capability_lookup(process_t *process,
		cap_handle_t handle, uint64_t rights, kobject_t **out_object) {
	if(!process || !out_object) return -EINVAL;
	*out_object = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_MEMORY_OBJECT, rights, out_object);
	if(ret == -EINVAL)
		ret = capability_lookup(&process->capabilities, handle,
			KOBJECT_TYPE_MEMORY_SLICE, rights, out_object);
	return ret;
}

int memory_capability_create(process_t *process, size_t size,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle) {
	if(!out_handle) return -EINVAL;
	*out_handle = CAP_HANDLE_INVALID;
	int ret = memory_capability_process_accepts_install(process);
	if(ret != 0) return ret;
	uint64_t valid_rights = CAP_RIGHT_MEMORY_ALL
		| ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE;
	if(rights == 0 || (rights & ~valid_rights)) return -EINVAL;

	memory_object_t *object;
	ret = memory_object_create(size, &object);
	if(ret != 0) return ret;
	ret = memory_object_commit(object);
	if(ret == 0) ret = capability_install(&process->capabilities,
		&object->object, rights, flags, out_handle);
	if(ret != 0) {
		memory_object_destroy(object);
		return ret;
	}
	/* capability entry 接管长期引用，释放 create 返回的初始引用。 */
	kobject_put(&object->object);
	return 0;
}

int memory_capability_map(process_t *process, cap_handle_t handle,
	uintptr_t vaddr, uint32_t protections) {
	return memory_capability_map_process(process, handle, process,
		vaddr, protections);
}

int memory_capability_map_process(process_t *source_process,
	cap_handle_t memory_handle, process_t *target_process,
	uintptr_t vaddr, uint32_t protections) {
	if(!source_process || !target_process) return -EINVAL;
	kobject_t *object = NULL;
	int ret = memory_mapping_capability_lookup(source_process, memory_handle,
		CAP_RIGHT_MEMORY_MAP, &object);
	if(ret == 0 && object->type == KOBJECT_TYPE_MEMORY_OBJECT)
		ret = memory_object_map_fixed(&target_process->address_space,
			container_of(object, memory_object_t, object), vaddr, protections);
	else if(ret == 0)
		ret = memory_slice_map_fixed(&target_process->address_space,
			container_of(object, memory_slice_t, object), vaddr, protections);
	if(object) kobject_put(object);
	return ret;
}

int memory_capability_unmap(process_t *process, cap_handle_t handle) {
	kobject_t *object = NULL;
	int ret = memory_mapping_capability_lookup(process, handle,
		CAP_RIGHT_MEMORY_MAP, &object);
	if(ret == 0 && object->type == KOBJECT_TYPE_MEMORY_OBJECT)
		ret = memory_object_unmap_in(
			container_of(object, memory_object_t, object),
			&process->address_space);
	else if(ret == 0)
		ret = memory_slice_unmap_in(
			container_of(object, memory_slice_t, object),
			&process->address_space);
	if(object) kobject_put(object);
	return ret;
}

int memory_capability_protect(process_t *process, cap_handle_t handle,
	uint32_t protections) {
	kobject_t *object = NULL;
	int ret = memory_mapping_capability_lookup(process, handle,
		CAP_RIGHT_MEMORY_PROTECT, &object);
	if(ret == 0 && object->type == KOBJECT_TYPE_MEMORY_OBJECT)
		ret = memory_object_protect_in(
			container_of(object, memory_object_t, object),
			&process->address_space, protections);
	else if(ret == 0)
		ret = memory_slice_protect_in(
			container_of(object, memory_slice_t, object),
			&process->address_space, protections);
	if(object) kobject_put(object);
	return ret;
}

int memory_capability_seal(process_t *process, cap_handle_t handle,
	size_t offset, size_t length, uint8_t seals) {
	memory_object_t *object = NULL;
	int ret = memory_capability_lookup(process, handle,
		CAP_RIGHT_MEMORY_SEAL, &object);
	if(ret == 0) ret = memory_object_seal_range(object, offset, length, seals);
	if(object) kobject_put(&object->object);
	return ret;
}

int memory_capability_duplicate(process_t *process, cap_handle_t source,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle) {
	if(!process) return -EINVAL;
	return capability_duplicate(&process->capabilities, source, rights,
		flags, out_handle);
}

int memory_capability_derive(process_t *source_process, cap_handle_t source,
	process_t *target_process, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle) {
	if(!source_process || !target_process) return -EINVAL;
	int ret = memory_capability_process_accepts_install(target_process);
	if(ret != 0) return ret;
	return capability_derive(&source_process->capabilities, source,
		&target_process->capabilities, rights, flags, out_handle);
}

int memory_capability_move(process_t *source_process, cap_handle_t source,
	process_t *target_process, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle) {
	if(!source_process || !target_process) return -EINVAL;
	int ret = memory_capability_process_accepts_install(target_process);
	if(ret != 0) return ret;
	return capability_move(&source_process->capabilities, source,
		&target_process->capabilities, rights, flags, out_handle);
}

int memory_capability_close(process_t *process, cap_handle_t handle) {
	if(!process) return -EINVAL;
	return capability_close(&process->capabilities, handle);
}

int memory_capability_revoke(process_t *process, cap_handle_t handle) {
	if(!process) return -EINVAL;
	return capability_revoke(&process->capabilities, handle);
}
