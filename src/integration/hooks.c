#include <integration/hooks.h>
#include <integration/manifest.h>

#include "../arch/x86_64/integration/syscall_transport.h"

#include <kernel/integration_test.h>
#include <kernel/intr.h>
#include <kernel/syscall.h>
#include <kernel/apic.h>
#include <kernel/cpu.h>
#include <kernel/log.h>

#include <utils/atomic.h>

static volatile uint32_t fatal_owner_nmi_handled;

void integration_hook_emit(integration_hook_event_t event,
		uintptr_t argument0, uintptr_t argument1) {
	(void)argument1;
	switch(event) {
		case INTEGRATION_HOOK_EVENT_ROOT_BOOTSTRAP_STAGE:
			integration_test_root_bootstrap_stage(argument0, argument1);
			break;
		case INTEGRATION_HOOK_EVENT_INJECT:
			integration_test_inject((integration_test_injection_id_t)argument0);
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
		case INTEGRATION_HOOK_EVENT_FATAL_OWNER_READY:
			if(integration_test_injection_enabled(
					INTEGRATION_TEST_INJECTION_FATAL_OWNER_NMI)) {
				atomic_store(&fatal_owner_nmi_handled, 0, ATOMIC_RELEASE);
				printk("test: injecting fatal owner NMI\n");
				apic_ipi_send(per_cpu->apic_id, IPI_NMI, 0);
				while(!atomic_load(&fatal_owner_nmi_handled, ATOMIC_ACQUIRE))
					asm volatile("pause");
				printk("test: fatal owner NMI returned\n");
			}
			break;
		case INTEGRATION_HOOK_EVENT_FATAL_OWNER_NMI_HANDLED:
			atomic_store(&fatal_owner_nmi_handled, 1, ATOMIC_RELEASE);
			break;
		case INTEGRATION_HOOK_EVENT_PANIC_EXIT:
			integration_test_panic_exit(argument0);
		default:
			break;
	}
}

uintptr_t integration_hook_query(integration_hook_query_t query,
		uintptr_t argument0, uintptr_t argument1) {
	switch(query) {
		case INTEGRATION_HOOK_QUERY_ROOT_MAPPING_METADATA_FAULT:
			return integration_test_root_mapping_metadata_fault();
		case INTEGRATION_HOOK_QUERY_SYSCALL_OVERRIDE: {
			struct intr_regs_frame *frame = (struct intr_regs_frame *)argument0;
			if(frame->regs.rax == SYSCALL_THREAD_YIELD) {
				int64_t result;
				if(!integration_test_wait_yield_override(&result)) return 0;
				frame->regs.rax = result;
				return 1;
			}
			return integration_test_syscall_transport_dispatch(frame);
		}
		case INTEGRATION_HOOK_QUERY_THREAD_CREATE_FAULT:
			return integration_test_thread_fault((uint32_t)argument0,
				(struct process *)argument1);
		case INTEGRATION_HOOK_QUERY_FAULT_ENABLED:
			return integration_test_injection_enabled(
				(integration_test_injection_id_t)argument0);
		default:
			return 0;
	}
}

void integration_test_thread_create_fault_arm(uint32_t point) {
	integration_test_thread_fault_arm(point);
}
