#include <kernel/device_claim_authority.h>

#include <kernel/io.h>
#include <utils/debug.h>

#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#endif

static int operation_begin(device_claim_pio_resource_object_t *resource,
		process_t *process, uint64_t offset, uint32_t width, uint16_t *out_port) {
	if((width != 1 && width != 2 && width != 4)
			|| offset > resource->resource.granted_length
			|| width > resource->resource.granted_length - offset
			|| resource->detail.base > UINT16_MAX
			|| resource->resource.granted_offset > UINT16_MAX
				- resource->detail.base
			|| offset > UINT16_MAX - resource->detail.base
				- resource->resource.granted_offset)
		return -ERANGE;
	uint32_t width_bit = width == 1 ? ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_8
		: width == 2 ? ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_16
		: ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_32;
	if(!(resource->detail.width_mask & width_bit)) return -EPERM;
	device_claim_authority_t *claim = resource->claim;
	if(claim->owner_identity != process->address_space.identity)
		return -EKEYREVOKED;
	raw_spinlock_acquire(&claim->operation_lock);
	int ret = 0;
	if(atomic_load(&claim->state, ATOMIC_ACQUIRE)
			!= DEVICE_CLAIM_AUTHORITY_ACTIVE) ret = -EKEYREVOKED;
	else if(claim->active_operations == UINT32_MAX) ret = -EOVERFLOW;
	else claim->active_operations++;
	raw_spinlock_release(&claim->operation_lock);
	if(ret == 0) *out_port = (uint16_t)(resource->detail.base
		+ resource->resource.granted_offset + offset);
	return ret;
}

static void operation_end(device_claim_authority_t *claim) {
	raw_spinlock_acquire(&claim->operation_lock);
	if(claim->active_operations == 0)
		panic("device claim PIO: operation gate underflow");
	claim->active_operations--;
	raw_spinlock_release(&claim->operation_lock);
	if(atomic_load(&claim->state, ATOMIC_ACQUIRE)
			== DEVICE_CLAIM_AUTHORITY_REVOKING)
		(void)device_claim_authority_revoke(claim, 1);
}

int64_t device_claim_pio_read_syscall(process_t *process, cap_handle_t handle,
		uint64_t offset, uint32_t width) {
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_DEVICE_CLAIM_PIO_RESOURCE,
		ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_READ, &base);
	uint32_t value = 0;
	device_claim_pio_resource_object_t *resource = base ? container_of(base,
		device_claim_pio_resource_object_t, object) : NULL;
	uint16_t port = 0;
	bool started = false;
	if(ret == 0) {
		ret = operation_begin(resource, process, offset, width, &port);
		started = ret == 0;
	}
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(ret == 0 && backend->pio_operation) backend->pio_operation(false);
	if(ret == 0) ret = backend->pio_read
		? backend->pio_read(port, width, &value) : -ENOTSUP;
#else
	if(ret == 0) value = width == 1 ? io_read8(port)
		: width == 2 ? io_read16(port) : io_read32(port);
#endif
	if(started) operation_end(resource->claim);
	if(base) kobject_put(base);
	return ret == 0 ? (int64_t)value : ret;
}

int64_t device_claim_pio_write_syscall(process_t *process, cap_handle_t handle,
		uint64_t offset, uint32_t width, uint32_t value) {
	if(width < 4 && width != 0 && value >= (UINT32_C(1) << (width * 8)))
		return -ERANGE;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_DEVICE_CLAIM_PIO_RESOURCE,
		ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_WRITE, &base);
	device_claim_pio_resource_object_t *resource = base ? container_of(base,
		device_claim_pio_resource_object_t, object) : NULL;
	uint16_t port = 0;
	bool started = false;
	if(ret == 0) {
		ret = operation_begin(resource, process, offset, width, &port);
		started = ret == 0;
	}
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(ret == 0 && backend->pio_operation) backend->pio_operation(true);
	if(ret == 0) ret = backend->pio_write
		? backend->pio_write(port, width, value) : -ENOTSUP;
#else
	if(ret == 0) {
		if(width == 1) io_write8(port, (uint8_t)value);
		else if(width == 2) io_write16(port, (uint16_t)value);
		else io_write32(port, value);
	}
#endif
	if(started) operation_end(resource->claim);
	if(base) kobject_put(base);
	return ret;
}
