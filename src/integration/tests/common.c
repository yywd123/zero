#include <integration/framework.h>
#include <integration/manifest.h>
#include <integration/platform.h>

#include <kernel/capability.h>
#include <kernel/intr.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/panic.h>

incbin_extern(ring3_common_abi);
incbin_extern(ring3_fault);
incbin_extern(ring3_ud);
incbin_extern(ring3_gp);

static int64_t test_smoke(void) {
	size_t payload_length;
	const void *payload = integration_test_runtime_payload(&payload_length);
	if(!payload) panic("test: runtime smoke payload is unavailable");
	return integration_test_platform_run_supervised_smoke(payload,
		payload_length);
}

static int64_t test_common_abi(void) {
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_common_abi, incbin_sizeof(ring3_common_abi), &process);
	cap_handle_t inspect_handle;
	cap_handle_t no_inspect_handle;
	if(capability_install(&process->capabilities, &process->object,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT, 0,
			&inspect_handle) != 0
			|| capability_install(&process->capabilities, &process->object,
				CAP_RIGHT_CLOSE, 0, &no_inspect_handle) != 0)
		panic("test: failed to install common ABI process capabilities");
	thread->saved_context->regs.rdi = inspect_handle;
	thread->saved_context->regs.rsi = no_inspect_handle;
	if(thread_start(thread) != 0) panic("test: common ABI thread_start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	return status == 0 ? 0 : -EINVAL;
}

static int64_t test_kernel_half_fault(void) {
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_fault, incbin_sizeof(ring3_fault), &process);
	if(thread_start(thread) != 0) panic("test: fault thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	bool valid = status == -INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.reason
			== ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT
		&& process->exit_record.fault_vector == INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.fault_address == UINT64_C(0xffff800000000000)
		&& process->exit_record.fault_instruction_pointer != 0;
	kobject_put(&process->object);
	return valid ? 0 : -EINVAL;
}

static int64_t test_ud(void) {
	return integration_test_platform_run_guest(&__ring3_ud,
		incbin_sizeof(ring3_ud), -INTERRUPT_VECTOR_INVALID_OPCODE);
}

static int64_t test_gp(void) {
	return integration_test_platform_run_guest(&__ring3_gp,
		incbin_sizeof(ring3_gp), -INTERRUPT_VECTOR_GENERAL_PROTECTION);
}

static const integration_test_case_t tests[] = {
	{ "smoke", test_smoke, 1 },
	{ "common_abi", test_common_abi, 1 },
	{ "kernel_half_fault", test_kernel_half_fault, 1 },
	{ "ud", test_ud, 1 },
	{ "gp", test_gp, 1 },
};

const integration_test_suite_t integration_test_common_suite = {
	.name = "common",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
