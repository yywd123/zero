#include "test.h"

#include <kernel/device_irq_route.h>
#include <kernel/device_test_backend.h>

static unsigned route_calls;
static uintptr_t route_ctrl_data;
static uint32_t route_gsi;

static unsigned install_calls;
static uint8_t install_vector;
static intr_handler_t install_handler;
static void *install_data;
static struct irq_controller *install_controller;
static uintptr_t install_ctrl_data;

static unsigned uninstall_calls;
static unsigned mask_calls;
static unsigned unmask_calls;
static int install_result = 0;
static int uninstall_result = 0;
static int mask_result = 0;
static int unmask_result = 0;
static char sequence[32];
static unsigned sequence_count;

static void sequence_reset(void) {
	sequence_count = 0;
	install_result = uninstall_result = mask_result = unmask_result = 0;
}

static void sequence_push(char event) {
	if(sequence_count < sizeof(sequence)) sequence[sequence_count++] = event;
}

static struct intr_regs_frame *dummy_handler(struct intr_regs_frame *frame,
		void *data) {
	(void)data;
	return frame;
}

static int mock_irq_route(uint8_t isa_irq, uintptr_t *ctrl_data, uint32_t *gsi) {
	(void)isa_irq;
	route_calls++;
	*ctrl_data = route_ctrl_data;
	*gsi = route_gsi;
	return 0;
}

static int mock_irq_register_masked(uint8_t vector, intr_handler_t handler,
		void *data, struct irq_controller *controller, uintptr_t ctrl_data) {
	sequence_push('i');
	install_calls++;
	install_vector = vector;
	install_handler = handler;
	install_data = data;
	install_controller = controller;
	install_ctrl_data = ctrl_data;
	return install_result;
}

static int mock_irq_unregister(uint8_t vector, intr_handler_t handler,
		void *data) {
	(void)vector;
	(void)handler;
	(void)data;
	sequence_push('u');
	uninstall_calls++;
	return uninstall_result;
}

static int mock_irq_mask(uint8_t vector, intr_handler_t handler, void *data) {
	(void)vector;
	(void)handler;
	(void)data;
	sequence_push('k');
	mask_calls++;
	return mask_result;
}

static int mock_irq_unmask(uint8_t vector, intr_handler_t handler, void *data) {
	(void)vector;
	(void)handler;
	(void)data;
	sequence_push('w');
	unmask_calls++;
	return unmask_result;
}

static bool route_core_test(void) {
	route_calls = install_calls = uninstall_calls = mask_calls = unmask_calls = 0;
	sequence_reset();
	install_handler = NULL;
	install_data = NULL;
	install_controller = NULL;
	install_ctrl_data = 0;
	route_ctrl_data = 0x10005;
	route_gsi = 7;

	device_test_backend_t backend = {
		.irq_route = mock_irq_route,
		.irq_register_masked = mock_irq_register_masked,
		.irq_unregister = mock_irq_unregister,
		.irq_mask = mock_irq_mask,
		.irq_unmask = mock_irq_unmask,
	};
	device_test_backend_set(&backend);

	int payload = 0;
	device_irq_route_t route;
	TEST_CHECK(device_irq_route_isa_acquire(5, &route) == 0);
	TEST_CHECK(route_calls == 1);
	TEST_CHECK(route.kind == DEVICE_IRQ_ROUTE_KIND_ISA);
	TEST_CHECK(route.gsi == 7);
	TEST_CHECK(route.ctrl_data == 0x10005);
	TEST_CHECK(device_irq_route_isa_acquire(5, NULL) == -EINVAL);
	TEST_CHECK(route_calls == 1);

	TEST_CHECK(device_irq_route_install(&route, 0x42, dummy_handler,
		&payload) == 0);
	TEST_CHECK(install_calls == 1);
	TEST_CHECK(install_vector == 0x42);
	TEST_CHECK(install_handler == dummy_handler);
	TEST_CHECK(install_data == &payload);
	TEST_CHECK(install_ctrl_data == 0x10005);

	TEST_CHECK(device_irq_route_mask(&route, 0x42, dummy_handler,
		&payload) == 0);
	TEST_CHECK(device_irq_route_unmask(&route, 0x42, dummy_handler,
		&payload) == 0);
	TEST_CHECK(device_irq_route_uninstall(&route, 0x42, dummy_handler,
		&payload) == 0);
	TEST_CHECK(mask_calls == 1);
	TEST_CHECK(unmask_calls == 1);
	TEST_CHECK(uninstall_calls == 1);

	/* 旧的兼容入口仍透传同一组事实。 */
	TEST_CHECK(device_irq_route_isa(5, &route_ctrl_data, &route_gsi) == 0);
	TEST_CHECK(route_ctrl_data == 0x10005 && route_gsi == 7);
	TEST_CHECK(device_irq_register_masked(0x43, dummy_handler, &payload,
		0x10006) == 0);
	TEST_CHECK(install_vector == 0x43);
	TEST_CHECK(install_ctrl_data == 0x10006);
	TEST_CHECK(device_irq_route_isa(5, NULL, &route_gsi) == -EINVAL);

	device_irq_route_t unknown = route;
	unknown.kind = (device_irq_route_kind_t)99;
	TEST_CHECK(device_irq_route_install(&unknown, 0x44, dummy_handler,
		&payload) == -ENOTSUP);
	TEST_CHECK(device_irq_route_install(NULL, 0x44, dummy_handler,
		&payload) == -EINVAL);
	TEST_CHECK(device_irq_route_install(&route, 0x44, NULL,
		&payload) == -EINVAL);

	device_test_backend_set(NULL);
	TEST_CHECK(device_irq_route_isa_acquire(5, &route) == -ENOTSUP);
	return true;
}

static bool route_revoke_test(void) {
	device_test_backend_t backend = {
		.irq_route = mock_irq_route,
		.irq_register_masked = mock_irq_register_masked,
		.irq_unregister = mock_irq_unregister,
		.irq_mask = mock_irq_mask,
		.irq_unmask = mock_irq_unmask,
	};
	device_test_backend_set(&backend);
	route_calls = install_calls = uninstall_calls = mask_calls = unmask_calls = 0;
	sequence_reset();
	route_ctrl_data = 0x10005;
	route_gsi = 7;
	int payload = 0;
	device_irq_route_t route;
	TEST_CHECK(device_irq_route_isa_acquire(5, &route) == 0);
	TEST_CHECK(device_irq_route_install(&route, 0x42, dummy_handler,
		&payload) == 0);
	sequence_count = 0;

	/* 正常撤销：先 mask，再 uninstall。 */
	TEST_CHECK(device_irq_route_revoke(&route, 0x42, dummy_handler,
		&payload) == 0);
	TEST_CHECK(sequence_count == 2);
	TEST_CHECK(sequence[0] == 'k' && sequence[1] == 'u');
	TEST_CHECK(mask_calls == 1 && uninstall_calls == 1);

	/* mask 失败时不能拆 handler，必须把错误交给调用者。 */
	route_calls = install_calls = uninstall_calls = mask_calls = unmask_calls = 0;
	sequence_reset();
	TEST_CHECK(device_irq_route_install(&route, 0x42, dummy_handler,
		&payload) == 0);
	sequence_count = 0;
	mask_result = -EIO;
	TEST_CHECK(device_irq_route_revoke(&route, 0x42, dummy_handler,
		&payload) == -EIO);
	TEST_CHECK(sequence_count == 1 && sequence[0] == 'k');
	TEST_CHECK(uninstall_calls == 0);

	/* uninstall 失败时如实返回，不伪装撤销完成。 */
	mask_result = 0;
	uninstall_result = -EBUSY;
	TEST_CHECK(device_irq_route_revoke(&route, 0x42, dummy_handler,
		&payload) == -EBUSY);
	TEST_CHECK(sequence_count == 3 && sequence[1] == 'k'
		&& sequence[2] == 'u');
	TEST_CHECK(mask_calls == 2 && uninstall_calls == 1);

	/* 兼容入口也必须走同一条 mask → uninstall 撤销顺序。 */
	uninstall_result = 0;
	sequence_reset();
	route_calls = install_calls = uninstall_calls = mask_calls = unmask_calls = 0;
	TEST_CHECK(device_irq_register_masked(0x43, dummy_handler, &payload,
		0x10006) == 0);
	sequence_count = 0;
	TEST_CHECK(device_irq_unregister(0x43, dummy_handler, &payload) == 0);
	TEST_CHECK(sequence_count == 2);
	TEST_CHECK(sequence[0] == 'k' && sequence[1] == 'u');

	/* 非法参数在进入 backend 前拒绝。 */
	sequence_reset();
	TEST_CHECK(device_irq_route_revoke(&route, 0x43, NULL, &payload) == -EINVAL);
	TEST_CHECK(sequence_count == 0);
	device_irq_route_t unknown = route;
	unknown.kind = (device_irq_route_kind_t)99;
	TEST_CHECK(device_irq_route_revoke(&unknown, 0x43, dummy_handler,
		&payload) == -ENOTSUP);
	TEST_CHECK(sequence_count == 0);
	return true;
}

bool irq_route_test(void) {
	return route_core_test() && route_revoke_test();
}
