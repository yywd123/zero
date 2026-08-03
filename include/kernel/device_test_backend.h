#pragma once

#ifdef ZERO_HOST_TEST

#include <kernel/capability.h>
#include <kernel/intr.h>

struct address_space;
struct process;

typedef struct device_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
	void (*lock)(void);
	void (*unlock)(void);
	int (*pio_read)(uint16_t port, uint32_t width, uint32_t *out_value);
	int (*pio_write)(uint16_t port, uint32_t width, uint32_t value);
	void (*pio_operation)(bool write);
	int (*map_physical)(struct address_space *address_space, uintptr_t vaddr,
		uintptr_t paddr, size_t length, bool writable);
	int (*unmap_physical)(struct address_space *address_space, uintptr_t vaddr,
		size_t length);
	int (*cleanup_stage)(uint32_t stage);
	int (*irq_route)(uint8_t isa_irq, uintptr_t *ctrl_data, uint32_t *gsi);
	int (*irq_register_masked)(uint8_t vector, intr_handler_t handler,
		void *data, struct irq_controller *controller, uintptr_t ctrl_data);
	int (*irq_unregister)(uint8_t vector, intr_handler_t handler, void *data);
	int (*irq_mask)(uint8_t vector, intr_handler_t handler, void *data);
	int (*irq_unmask)(uint8_t vector, intr_handler_t handler, void *data);
	void (*irq_registered)(void *authority);
	void (*accept_interleave)(struct process *process, cap_handle_t proposal,
		bool consumed);
	void (*claim_prepare)(uint32_t backend_kind);
} device_test_backend_t;

void device_test_backend_set(const device_test_backend_t *backend);
const device_test_backend_t *device_test_backend_get(void);

#endif
