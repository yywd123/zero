#include <kernel/device_irq_route.h>

#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#else
#include <kernel/ioapic.h>
#endif

int device_irq_route_isa(uint8_t isa_irq, uintptr_t *ctrl_data, uint32_t *gsi) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_route
		? backend->irq_route(isa_irq, ctrl_data, gsi) : -ENOTSUP;
#else
	return ioapic_isa_irq_route(isa_irq, ctrl_data, gsi);
#endif
}

int device_irq_register_masked(uint8_t vector, intr_handler_t handler,
		void *data, uintptr_t ctrl_data) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_register_masked
		? backend->irq_register_masked(vector, handler, data, NULL, ctrl_data)
		: -ENOTSUP;
#else
	return irq_register_masked(vector, handler, data, &g_ioapic_controller,
		ctrl_data);
#endif
}

int device_irq_unregister(uint8_t vector, intr_handler_t handler, void *data) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_unregister
		? backend->irq_unregister(vector, handler, data) : -ENOTSUP;
#else
	return irq_unregister(vector, handler, data);
#endif
}

int device_irq_mask(uint8_t vector, intr_handler_t handler, void *data) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_mask ? backend->irq_mask(vector, handler, data)
		: -ENOTSUP;
#else
	return irq_mask(vector, handler, data);
#endif
}

int device_irq_unmask(uint8_t vector, intr_handler_t handler, void *data) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->irq_unmask
		? backend->irq_unmask(vector, handler, data) : -ENOTSUP;
#else
	return irq_unmask(vector, handler, data);
#endif
}
