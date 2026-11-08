#include <kernel/device_irq_route.h>

#include <zero/experimental/device.h>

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

int device_irq_route_isa_typed(uint8_t isa_irq, uint32_t trigger,
		uint32_t polarity, uintptr_t *ctrl_data, uint32_t *gsi) {
	if(trigger != ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL
			&& trigger != ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_EDGE)
		return -ENOTSUP;
	if(polarity != ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH
			&& polarity != ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_LOW)
		return -ENOTSUP;
	int ret = device_irq_route_isa(isa_irq, ctrl_data, gsi);
	if(ret != 0) return ret;
#ifdef ZERO_HOST_TEST
	/* host backend 只提供 gsi；typed 组合的合法性由生产实现验证。 */
	return 0;
#else
	uintptr_t data = *ctrl_data;
	data &= ~(IOAPIC_CTRL_LEVEL | IOAPIC_CTRL_ACTIVE_LOW);
	if(trigger == ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL)
		data |= IOAPIC_CTRL_LEVEL;
	if(polarity == ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_LOW)
		data |= IOAPIC_CTRL_ACTIVE_LOW;
	*ctrl_data = data;
	return 0;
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
