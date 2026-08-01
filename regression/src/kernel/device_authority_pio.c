#include <kernel/synthetic_device.h>
#include <kernel/device_test_backend.h>

#include "device_authority_internal.h"

#include <kernel/io.h>
#include <kernel/process.h>

#include <utils/debug.h>

static int pio_access_validate_locked(synthetic_device_resource_t *resource,
		process_t *caller, uint64_t offset, uint32_t width, uint16_t *out_port) {
	if(!resource || !caller || !out_port
			|| (width != 1 && width != 2 && width != 4)) return -EINVAL;
	if(resource->claim->owner != caller) return -EKEYREVOKED;
	process_state_t state = process_state_load(caller);
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE) return -EKEYREVOKED;
	if(!device_authority_resource_active_locked(resource)) return -EKEYREVOKED;
	const device_v1_resource_descriptor_t *descriptor = &resource->authority.resource;
	if(descriptor->type != DEVICE_V1_RESOURCE_PIO) return -ENOTSUP;
	if(offset >= descriptor->length || width > descriptor->length - offset)
		return -ERANGE;
	if(descriptor->base > UINT16_MAX || offset > UINT16_MAX - descriptor->base)
		return -ERANGE;
	*out_port = (uint16_t)(descriptor->base + offset);
	return 0;
}

static int pio_operation_begin_locked(synthetic_device_resource_t *resource,
		process_t *caller, uint64_t offset, uint32_t width, uint16_t *out_port) {
	int ret = pio_access_validate_locked(resource, caller, offset, width, out_port);
	if(ret != 0) return ret;
	device_pio_operation_gate_t *gate = device_authority_pio_gate_locked(
		resource->claim, resource->authority.resource.identity);
	if(!gate) return -EKEYREVOKED;
	if(gate->state != DEVICE_PIO_GATE_OPEN) return -EKEYREVOKED;
	if(gate->active == UINT32_MAX) return -EOVERFLOW;
	gate->active++;
	return 0;
}

static void pio_operation_end(synthetic_device_resource_t *resource) {
	bool queue_cleanup = false;
	irq_flags_t flags = synthetic_lock();
	device_pio_operation_gate_t *gate = device_authority_pio_gate_locked(
		resource->claim, resource->authority.resource.identity);
	if(!gate || gate->active == 0)
		panic("synthetic device: PIO operation gate underflow");
	gate->active--;
	if(gate->active == 0 && gate->state == DEVICE_PIO_GATE_CLOSING) {
		gate->state = DEVICE_PIO_GATE_DRAINED;
		queue_cleanup = true;
	}
	synthetic_unlock(flags);
	if(queue_cleanup && !device_authority_claim_queue_cleanup(resource->claim))
		panic("synthetic device: drained PIO cleanup debt lost claim");
}

int64_t device_pio_read_syscall(process_t *process, cap_handle_t handle,
		uint64_t offset, uint32_t width) {
	synthetic_device_resource_t *resource = NULL;
	int ret = device_authority_resource_lookup(process, handle,
		CAP_RIGHT_DEVICE_PIO_READ, &resource);
	if(ret == -EPIPE) ret = -EKEYREVOKED;
	uint32_t value = 0;
	bool operation_started = false;
	if(ret == 0) {
		irq_flags_t flags = synthetic_lock();
		uint16_t port;
		ret = pio_operation_begin_locked(resource, process, offset, width, &port);
		operation_started = ret == 0;
		synthetic_unlock(flags);
#ifdef ZERO_HOST_TEST
		const device_test_backend_t *backend = device_test_backend_get();
		if(ret == 0 && backend->pio_operation)
			backend->pio_operation(false);
		if(ret == 0) ret = backend->pio_read
			? backend->pio_read(port, width, &value) : -ENOTSUP;
#else
		if(ret == 0) value = width == 1 ? io_read8(port)
			: width == 2 ? io_read16(port) : io_read32(port);
#endif
		if(operation_started) pio_operation_end(resource);
	}
	if(resource) kobject_put(&resource->object);
	return ret == 0 ? (int64_t)value : ret;
}

int device_pio_write_syscall(process_t *process, cap_handle_t handle,
		uint64_t offset, uint32_t width, uint32_t value) {
	synthetic_device_resource_t *resource = NULL;
	int ret = device_authority_resource_lookup(process, handle,
		CAP_RIGHT_DEVICE_PIO_WRITE, &resource);
	if(ret == -EPIPE) ret = -EKEYREVOKED;
	if(ret == 0 && width < 4 && value >= (UINT32_C(1) << (width * 8)))
		ret = -ERANGE;
	bool operation_started = false;
	if(ret == 0) {
		irq_flags_t flags = synthetic_lock();
		uint16_t port;
		ret = pio_operation_begin_locked(resource, process, offset, width, &port);
		operation_started = ret == 0;
		synthetic_unlock(flags);
#ifdef ZERO_HOST_TEST
		const device_test_backend_t *backend = device_test_backend_get();
		if(ret == 0 && backend->pio_operation)
			backend->pio_operation(true);
		if(ret == 0) ret = backend->pio_write
			? backend->pio_write(port, width, value) : -ENOTSUP;
#else
		if(ret == 0) {
			if(width == 1) io_write8(port, (uint8_t)value);
			else if(width == 2) io_write16(port, (uint16_t)value);
			else io_write32(port, value);
		}
#endif
		if(operation_started) pio_operation_end(resource);
	}
	if(resource) kobject_put(&resource->object);
	return ret;
}
