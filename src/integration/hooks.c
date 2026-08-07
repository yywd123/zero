#include <integration/hooks.h>
#include <integration/manifest.h>

#include <kernel/integration_test.h>

void integration_hook_emit(integration_hook_event_t event,
		uintptr_t argument0, uintptr_t argument1) {
	(void)argument1;
	switch(event) {
		case INTEGRATION_HOOK_EVENT_INJECT:
			integration_test_inject((uint32_t)argument0);
			break;
		case INTEGRATION_HOOK_EVENT_SCHED_COMMITTED:
			integration_test_scheduler_commit();
			break;
		case INTEGRATION_HOOK_EVENT_ADDRESS_SPACE_LAST_RELEASE:
			integration_test_address_space_last_release();
			break;
		case INTEGRATION_HOOK_EVENT_WAIT_CALLBACK:
			integration_test_wait_formal_callback(argument0
				== INTEGRATION_HOOK_WAIT_CAPABILITY_DEPENDENCY);
			break;
		case INTEGRATION_HOOK_EVENT_INTERRUPT_POST_EOI:
			integration_test_device_interrupt_eoi((uint8_t)argument0);
			break;
		case INTEGRATION_HOOK_EVENT_PANIC_EXIT:
			integration_test_panic_exit();
		default:
			break;
	}
}

uintptr_t integration_hook_query(integration_hook_query_t query,
		uintptr_t argument0, uintptr_t argument1) {
	switch(query) {
		case INTEGRATION_HOOK_QUERY_SYSCALL_OVERRIDE:
			return integration_test_wait_syscall_override(
				(struct intr_regs_frame *)argument0);
		case INTEGRATION_HOOK_QUERY_THREAD_CREATE_FAULT:
			return integration_test_thread_fault((uint32_t)argument0,
				(struct process *)argument1);
		case INTEGRATION_HOOK_QUERY_FAULT_ENABLED:
			return integration_test_runtime_config()->inject_mask
				& (uint32_t)argument0;
		default:
			return 0;
	}
}

void qemu_test_thread_create_fault_arm(uint32_t point) {
	integration_test_thread_fault_arm(point);
}

#if ZERO_DEVICE_V1_REGRESSION
void qemu_test_synthetic_accept_hook(struct process *process,
		uint64_t proposal_handle, bool consumed) {
	integration_test_device_regression_synthetic_accept(process, proposal_handle,
		consumed);
}
#endif
