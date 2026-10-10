#include <integration/framework.h>
#include <integration/manifest.h>
#include <integration/platform.h>

#include <kernel/capability.h>
#include <kernel/intr.h>
#include <kernel/log.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/panic.h>
#include <mm/buddy.h>


incbin_extern(ring3_ud);
incbin_extern(ring3_gp);
incbin_extern(ring3_syscall_frame);
incbin_extern(ring3_ownership);
incbin_extern(ring3_debug_write);

static int64_t run_supervisor_reclaim(const void *payload, size_t payload_length) {
	process_t *process = integration_test_platform_start_supervised_smoke(payload,
		payload_length);
	int64_t status = integration_test_platform_wait_process_death(process);
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd && !process->resource_account
		&& list_empty(&process->address_space.mappings);
	printk("test: smoke supervisor dead=%u status=%ld\n", dead_valid, status);
	if(status == 0 && dead_valid)
		printk("test: supervisor spawned runtime smoke verified\n");
	else
		printk("test: smoke supervisor exit status=%ld reason=%u flags=%x\n",
			status, process->exit_record.reason, process->exit_record.flags);
	kobject_put(&process->object);
	if(status == -EAGAIN) return -EAGAIN;
	return status == 0 && dead_valid ? 0 : -EINVAL;
}

static int64_t test_thread_control_reclaim(void) {
	size_t payload_length;
	const void *payload = integration_test_runtime_payload(&payload_length);
	if(!payload) panic("test: runtime smoke payload is unavailable");
	uint64_t baseline = buddy_allocated_pages();
	int64_t status = run_supervisor_reclaim(payload,
		payload_length);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(status == 0) printk("test: thread-control case-local page-baseline PASS\n");
	return status;
}

static int64_t test_debug_write_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	int64_t status = run_supervisor_reclaim(
		&__ring3_debug_write, incbin_sizeof(ring3_debug_write));
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(status == 0) printk("test: debug-write case-local page-baseline PASS\n");
	return status;
}

static int64_t test_ownership_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	int64_t status = run_supervisor_reclaim(
		&__ring3_ownership, incbin_sizeof(ring3_ownership));
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(status == 0) printk("test: ownership case-local page-baseline PASS\n");
	return status;
}

static int64_t test_supervisor_child_fault_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process = integration_test_platform_start_supervised_smoke(
		&__ring3_ud, incbin_sizeof(ring3_ud));
	int64_t status = integration_test_platform_wait_process_death(process);
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd && !process->resource_account
		&& list_empty(&process->address_space.mappings);
	/* child的UD2经WAIT交给Ring 3 supervisor；121是其异常child分类，不是Kernel错误码。 */
	bool exit_valid = status == 121 && dead_valid
		&& process->exit_record.reason == ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
		&& process->exit_record.status == 121
		&& process->exit_record.fault_vector == 0
		&& process->exit_record.fault_address == 0;
	printk("test: supervisor-child-fault dead=%u exit=%u status=%ld\n",
		dead_valid, exit_valid, status);
	kobject_put(&process->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(status == -EAGAIN) return -EAGAIN;
	return exit_valid ? 0 : -EINVAL;
}

static int64_t test_syscall_frame_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		&__ring3_syscall_frame, incbin_sizeof(ring3_syscall_frame), &process,
		false, NULL, false);
	if(thread_start(thread) != 0) panic("test: syscall-frame thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	bool frame_valid = status == 0
		&& process->exit_record.reason == ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
		&& process->exit_record.status == 0
		&& process->exit_record.fault_vector == 0
		&& process->exit_record.fault_address == 0;
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd && !process->resource_account
		&& list_empty(&process->address_space.mappings);
	printk("test: syscall-frame frame=%u dead=%u status=%ld\n",
		frame_valid, dead_valid, status);
	kobject_put(&process->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(!frame_valid || !dead_valid) return -EINVAL;
	printk("test: syscall-frame DEAD/page-baseline PASS\n");
	return 0;
}

static int64_t run_instruction_fault_reclaim(const void *image,
		size_t image_size, uint32_t vector) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		image, image_size, &process, false, NULL, false);
	if(thread_start(thread) != 0) panic("test: instruction-fault thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	/* 两个guest的首条指令即触发异常；不套用syscall返回检查的saved RIP。 */
	bool fault_valid = status == -(int64_t)vector
		&& process->exit_record.reason == ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT
		&& process->exit_record.fault_vector == vector
		&& process->exit_record.fault_address == 0
		&& process->exit_record.fault_instruction_pointer == INTEGRATION_TEST_CODE_VADDR;
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd && !process->resource_account
		&& list_empty(&process->address_space.mappings);
	printk("test: instruction-fault vector=%u fault=%u dead=%u rip=%lx\n",
		vector, fault_valid, dead_valid, process->exit_record.fault_instruction_pointer);
	kobject_put(&process->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(!fault_valid || !dead_valid) return -EINVAL;
	printk("test: instruction-fault vector=%u DEAD/page-baseline PASS\n", vector);
	return 0;
}

static int64_t test_ud_fault_reclaim(void) {
	return run_instruction_fault_reclaim(&__ring3_ud,
		incbin_sizeof(ring3_ud), INTERRUPT_VECTOR_INVALID_OPCODE);
}

static int64_t test_gp_fault_reclaim(void) {
	return run_instruction_fault_reclaim(&__ring3_gp,
		incbin_sizeof(ring3_gp), INTERRUPT_VECTOR_GENERAL_PROTECTION);
}

static const integration_test_case_t tests[] = {
	{ "thread_control_reclaim", test_thread_control_reclaim, 1 },
	{ "debug_write_reclaim", test_debug_write_reclaim, 1 },
	{ "ownership_reclaim", test_ownership_reclaim, 1 },
	{ "supervisor_child_fault_reclaim", test_supervisor_child_fault_reclaim, 1 },
	{ "syscall_frame_reclaim", test_syscall_frame_reclaim, 1 },


	{ "ud_fault_reclaim", test_ud_fault_reclaim, 1 },
	{ "gp_fault_reclaim", test_gp_fault_reclaim, 1 },
};

const integration_test_suite_t integration_test_common_suite = {
	.name = "common",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
