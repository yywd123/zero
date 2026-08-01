#include <kernel/syscall_descriptor.h>

#include <kernel/user_copy.h>

int syscall_descriptor_copy_fixed(uintptr_t user_descriptor,
		void *out_descriptor, size_t fixed_size, uint16_t allowed_flags) {
	return syscall_descriptor_copy_fixed_version(user_descriptor,
		out_descriptor, fixed_size, SYSCALL_ABI_VERSION, allowed_flags);
}

int syscall_descriptor_copy_fixed_version(uintptr_t user_descriptor,
		void *out_descriptor, size_t fixed_size, uint16_t expected_version,
		uint16_t allowed_flags) {
	if(!out_descriptor || fixed_size < sizeof(syscall_descriptor_header_t))
		return -EINVAL;
	if(user_descriptor & (alignof(uint64_t) - 1)) return -EINVAL;

	syscall_descriptor_header_t header;
	int ret = copy_from_user(&header, (const void *)user_descriptor,
		sizeof(header));
	if(ret != 0) return ret;
	if(header.size < fixed_size) return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.version != expected_version) return -EPROTONOSUPPORT;
	if(header.flags & ~allowed_flags) return -EINVAL;

	ret = copy_from_user(out_descriptor, (const void *)user_descriptor,
		fixed_size);
	if(ret != 0) return ret;
	syscall_descriptor_header_t *snapshot = out_descriptor;
	if(snapshot->size != header.size || snapshot->version != header.version
			|| snapshot->flags != header.flags)
		return -EINVAL;
	return 0;
}
