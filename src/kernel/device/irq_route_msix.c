#include <kernel/device_irq_route_msix.h>

#include <utils/memutils.h>
#include <zero/errno.h>

static int identity_check(const device_irq_route_msix_identity_t *identity) {
	if(!identity) return -EINVAL;
	if(identity->device >= 32U || identity->function >= 8U)
		return -EINVAL;
	if(identity->table_entry > DEVICE_IRQ_ROUTE_MSIX_MAX_TABLE_ENTRY)
		return -EINVAL;
	return 0;
}

static int route_fail(device_irq_route_msix_t *route, int error) {
	route->state = DEVICE_IRQ_ROUTE_MSIX_FAULTED;
	return error != 0 ? error : -EIO;
}

static int entry_verify(device_irq_route_msix_t *route, bool expected_masked) {
	uint64_t address = 0;
	uint32_t data = 0;
	bool masked = false;
	int ret = route->backend->read_entry(route->private,
		&route->identity, &address, &data, &masked);
	if(ret != 0) return ret;
	if(address != route->message_address || data != route->message_data
			|| masked != expected_masked)
		return -EIO;
	return 0;
}

static int entry_write_and_verify(device_irq_route_msix_t *route,
		bool masked) {
	int ret = route->backend->write_entry(route->private, &route->identity,
		route->message_address, route->message_data, masked);
	if(ret != 0) return ret;
	return entry_verify(route, masked);
}

int device_irq_route_msix_acquire(device_irq_route_msix_t *route,
		const device_irq_route_msix_backend_t *backend, void *private,
		const device_irq_route_msix_identity_t *identity, uint8_t vector,
		uint64_t message_address, uint32_t message_data,
		uint64_t owner_generation) {
	if(!route || !backend || !backend->write_entry
			|| !backend->read_entry || !backend->uninstall)
		return -EINVAL;
	if(identity_check(identity) != 0) return -EINVAL;
	if(vector == 0 || (message_address & 3U) != 0
			|| message_address == 0
			|| (message_data & 0xffU) != (uint32_t)vector)
		return -EINVAL;

	memset(route, 0, sizeof(*route));
	route->identity = *identity;
	route->vector = vector;
	route->message_address = message_address;
	route->message_data = message_data;
	route->owner_generation = owner_generation;
	route->backend = backend;
	route->private = private;
	route->state = DEVICE_IRQ_ROUTE_MSIX_ACQUIRED;
	return 0;
}

int device_irq_route_msix_install_masked(device_irq_route_msix_t *route) {
	if(!route || !route->backend) return -EINVAL;
	if(route->state == DEVICE_IRQ_ROUTE_MSIX_REVOKED) return -EPERM;
	if(route->state != DEVICE_IRQ_ROUTE_MSIX_ACQUIRED) return -EALREADY;
	int ret = entry_write_and_verify(route, true);
	if(ret != 0) return route_fail(route, ret);
	route->state = DEVICE_IRQ_ROUTE_MSIX_INSTALLED_MASKED;
	return 0;
}

int device_irq_route_msix_unmask(device_irq_route_msix_t *route) {
	if(!route || !route->backend) return -EINVAL;
	if(route->state == DEVICE_IRQ_ROUTE_MSIX_UNMASKED) return -EALREADY;
	if(route->state != DEVICE_IRQ_ROUTE_MSIX_INSTALLED_MASKED
			&& route->state != DEVICE_IRQ_ROUTE_MSIX_MASKED)
		return -EPERM;
	int ret = entry_write_and_verify(route, false);
	if(ret != 0) return route_fail(route, ret);
	route->state = DEVICE_IRQ_ROUTE_MSIX_UNMASKED;
	return 0;
}

int device_irq_route_msix_mask(device_irq_route_msix_t *route) {
	if(!route || !route->backend) return -EINVAL;
	if(route->state != DEVICE_IRQ_ROUTE_MSIX_INSTALLED_MASKED
			&& route->state != DEVICE_IRQ_ROUTE_MSIX_UNMASKED
			&& route->state != DEVICE_IRQ_ROUTE_MSIX_MASKED)
		return -EPERM;
	int ret = entry_write_and_verify(route, true);
	if(ret != 0) return route_fail(route, ret);
	route->state = DEVICE_IRQ_ROUTE_MSIX_MASKED;
	return 0;
}

int device_irq_route_msix_revoke(device_irq_route_msix_t *route) {
	if(!route || !route->backend) return -EINVAL;
	if(route->state == DEVICE_IRQ_ROUTE_MSIX_REVOKED) return -EALREADY;
	if(route->state == DEVICE_IRQ_ROUTE_MSIX_ACQUIRED) return -EPERM;
	if(route->state != DEVICE_IRQ_ROUTE_MSIX_INSTALLED_MASKED
			&& route->state != DEVICE_IRQ_ROUTE_MSIX_UNMASKED
			&& route->state != DEVICE_IRQ_ROUTE_MSIX_MASKED
			&& route->state != DEVICE_IRQ_ROUTE_MSIX_FAULTED)
		return -EPERM;

	/* 撤销第一步必须证明 entry 已 masked；失败时保留 handler/route。 */
	int ret = entry_write_and_verify(route, true);
	if(ret != 0) return route_fail(route, ret);
	ret = route->backend->uninstall(route->private, &route->identity);
	if(ret != 0) return route_fail(route, ret);
	route->state = DEVICE_IRQ_ROUTE_MSIX_REVOKED;
	return 0;
}

device_irq_route_msix_state_t device_irq_route_msix_state(
		const device_irq_route_msix_t *route) {
	return route ? route->state : DEVICE_IRQ_ROUTE_MSIX_FAULTED;
}
