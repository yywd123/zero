#include <kernel/device_irq_route.h>

#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#else
#include <kernel/ioapic.h>
#endif

static int route_check(const device_irq_route_t *route) {
	if(!route) return -EINVAL;
	return route->kind == DEVICE_IRQ_ROUTE_KIND_ISA ? 0 : -ENOTSUP;
}

static device_irq_route_t isa_route_from_ctrl_data(uintptr_t ctrl_data) {
	device_irq_route_t route = {
		.kind = DEVICE_IRQ_ROUTE_KIND_ISA,
		.gsi = (uint32_t)ctrl_data,
		.ctrl_data = ctrl_data,
#ifndef ZERO_HOST_TEST
		.controller = &g_ioapic_controller,
#endif
	};
	return route;
}

int device_irq_route_isa_acquire(uint8_t isa_irq,
		device_irq_route_t *out_route) {
	if(!out_route) return -EINVAL;
	uintptr_t ctrl_data = 0;
	uint32_t gsi = 0;
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	int ret = backend->irq_route
		? backend->irq_route(isa_irq, &ctrl_data, &gsi) : -ENOTSUP;
	if(ret != 0) return ret;
	*out_route = (device_irq_route_t) {
		.kind = DEVICE_IRQ_ROUTE_KIND_ISA,
		.gsi = gsi,
		.ctrl_data = ctrl_data,
	};
	return 0;
#else
	int ret = ioapic_isa_irq_route(isa_irq, &ctrl_data, &gsi);
	if(ret != 0) return ret;
	*out_route = (device_irq_route_t) {
		.kind = DEVICE_IRQ_ROUTE_KIND_ISA,
		.gsi = gsi,
		.ctrl_data = ctrl_data,
		.controller = &g_ioapic_controller,
	};
	return 0;
#endif
}

int device_irq_route_install(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data) {
	int ret = route_check(route);
	if(ret != 0) return ret;
	if(!handler) return -EINVAL;
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_register_masked
		? backend->irq_register_masked(vector, handler, data,
				route->controller, route->ctrl_data) : -ENOTSUP;
#else
	return irq_register_masked(vector, handler, data, route->controller,
		route->ctrl_data);
#endif
}

int device_irq_route_uninstall(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data) {
	int ret = route_check(route);
	if(ret != 0) return ret;
	if(!handler) return -EINVAL;
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_unregister
		? backend->irq_unregister(vector, handler, data) : -ENOTSUP;
#else
	return irq_unregister(vector, handler, data);
#endif
}

int device_irq_route_mask(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data) {
	int ret = route_check(route);
	if(ret != 0) return ret;
	if(!handler) return -EINVAL;
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_mask ? backend->irq_mask(vector, handler, data)
		: -ENOTSUP;
#else
	return irq_mask(vector, handler, data);
#endif
}

int device_irq_route_unmask(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data) {
	int ret = route_check(route);
	if(ret != 0) return ret;
	if(!handler) return -EINVAL;
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_unmask ? backend->irq_unmask(vector, handler, data)
		: -ENOTSUP;
#else
	return irq_unmask(vector, handler, data);
#endif
}

int device_irq_route_revoke(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data) {
	if(!handler) return -EINVAL;
	int ret = device_irq_route_mask(route, vector, handler, data);
	if(ret != 0) return ret;
	return device_irq_route_uninstall(route, vector, handler, data);
}

int device_irq_route_isa(uint8_t isa_irq, uintptr_t *ctrl_data, uint32_t *gsi) {
	if(!ctrl_data || !gsi) return -EINVAL;
	device_irq_route_t route;
	int ret = device_irq_route_isa_acquire(isa_irq, &route);
	if(ret != 0) return ret;
	*ctrl_data = route.ctrl_data;
	*gsi = route.gsi;
	return 0;
}

int device_irq_register_masked(uint8_t vector, intr_handler_t handler,
		void *data, uintptr_t ctrl_data) {
	device_irq_route_t route = isa_route_from_ctrl_data(ctrl_data);
	return device_irq_route_install(&route, vector, handler, data);
}

int device_irq_unregister(uint8_t vector, intr_handler_t handler, void *data) {
	device_irq_route_t route = isa_route_from_ctrl_data(0);
	return device_irq_route_revoke(&route, vector, handler, data);
}

int device_irq_mask(uint8_t vector, intr_handler_t handler, void *data) {
	device_irq_route_t route = { .kind = DEVICE_IRQ_ROUTE_KIND_ISA };
	return device_irq_route_mask(&route, vector, handler, data);
}

int device_irq_unmask(uint8_t vector, intr_handler_t handler, void *data) {
	device_irq_route_t route = { .kind = DEVICE_IRQ_ROUTE_KIND_ISA };
	return device_irq_route_unmask(&route, vector, handler, data);
}
