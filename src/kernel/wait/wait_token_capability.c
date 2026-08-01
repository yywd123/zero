#include <kernel/wait_token_capability.h>

#include <kernel/syscall_descriptor.h>

static int wait_token_capability_lookup(process_t *process,
		cap_handle_t handle, uint64_t rights,
		wait_token_object_t **out_token) {
	if(!process || !out_token) return -EINVAL;
	*out_token = NULL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_WAIT_TOKEN, rights, &base);
	if(ret == 0)
		*out_token = container_of(base, wait_token_object_t, object);
	return ret;
}

static void wait_token_capability_revoked(void *context, int error) {
	wait_token_object_t *token = context;
	if(error == -EKEYREVOKED)
		(void)wait_token_object_revoke(token);
}

int wait_token_capability_create(process_t *process, uint64_t rights,
		uint32_t flags, cap_handle_t *out_handle) {
	if(!process || !out_handle) return -EINVAL;
	*out_handle = CAP_HANDLE_INVALID;
	if(rights == 0 || (rights & ~CAP_RIGHT_WAIT_TOKEN_ALL)) return -EINVAL;
	if(flags & ~CAP_ENTRY_FLAGS_MASK) return -EINVAL;

	wait_token_object_t *token = NULL;
	int ret = wait_token_object_create(&token);
	if(ret == 0) ret = capability_install(&process->capabilities,
		&token->object, rights, flags, out_handle);
	if(token) wait_token_object_put(token);
	return ret;
}

int wait_token_capability_create_descriptor(process_t *process,
		const zero_experimental_wait_token_create_descriptor_t *descriptor,
		cap_handle_t *out_handle) {
	if(out_handle) *out_handle = CAP_HANDLE_INVALID;
	if(!descriptor) return -EINVAL;
	if(descriptor->size < ZERO_EXPERIMENTAL_WAIT_TOKEN_CREATE_DESCRIPTOR_SIZE)
		return -EINVAL;
	if(descriptor->size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(descriptor->version != ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH)
		return -EPROTONOSUPPORT;
	if(descriptor->flags != 0 || descriptor->reserved0 != 0
			|| descriptor->reserved1 != 0)
		return -EINVAL;
	return wait_token_capability_create(process, descriptor->rights,
		descriptor->capability_flags, out_handle);
}

int64_t wait_token_capability_create_syscall(process_t *process,
		uintptr_t user_descriptor) {
	zero_experimental_wait_token_create_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_WAIT_TOKEN_CREATE_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	cap_handle_t result = CAP_HANDLE_INVALID;
	ret = wait_token_capability_create_descriptor(process, &descriptor,
		&result);
	return ret == 0 ? (int64_t)result : ret;
}

int wait_token_capability_bind(process_t *process, cap_handle_t handle,
		wait_token_object_t **out_token) {
	if(!process || !out_token) return -EINVAL;
	*out_token = NULL;
	wait_token_object_t *token = NULL;
	int ret = wait_token_capability_lookup(process, handle, CAP_RIGHT_WAIT_BIND,
		&token);
	capability_authority_ref_t authority = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(
		&process->capabilities, handle, &authority);
	if(ret == 0) ret = capability_dependency_attach_mode(
		&process->capabilities, handle, &authority,
		CAPABILITY_DEPENDENCY_REVOKE_ONLY, wait_token_capability_revoked, token,
		&token->bound_authority);
	if(ret == 0) ret = wait_token_object_bind(token);
	if(ret != 0 && token)
		capability_dependency_detach(&token->bound_authority);
	capability_authority_ref_release(&authority);
	if(ret == 0) {
		*out_token = token;
		return 0;
	}
	if(token) wait_token_object_put(token);
	return ret;
}

int wait_token_capability_cancel(process_t *process, cap_handle_t handle) {
	wait_token_object_t *token = NULL;
	int ret = wait_token_capability_lookup(process, handle,
		CAP_RIGHT_WAIT_CANCEL, &token);
	if(ret == 0) ret = wait_token_object_cancel(token);
	if(token) wait_token_object_put(token);
	return ret;
}
