#include "integration_test_framework.h"
#include "integration_test_platform.h"

#include <kernel/process.h>
#include <kernel/sched.h>
#include <mm/buddy.h>
#include <mm/kmalloc.h>
#include <kernel/memory_capability.h>
#include <mm/memory_object.h>
#include <utils/debug.h>

#define STRINGIFY_INNER(value) #value
#define STRINGIFY(value) STRINGIFY_INNER(value)

incbin_extern(ring3_write_code);
incbin_extern(ring3_exec_stack);
incbin_extern(ring3_self_unmap_code);
incbin_extern(ring3_self_protect_stack);

extern char __end_ring3_copy_to_user;
[[gnu::used, gnu::naked]] static void ring3_copy_to_user_image(void) {
	asm volatile(
		".incbin \"" STRINGIFY(ZERO_BIN_OUTPUT_DIR/integration/memory/ring3_copy_to_user.bin) "\"\n"
		".global __end_ring3_copy_to_user\n"
		"__end_ring3_copy_to_user:\n");
}

static int64_t test_copy_to_user(void) {
	return integration_test_platform_run_guest(ring3_copy_to_user_image,
		(uintptr_t)&__end_ring3_copy_to_user
			- (uintptr_t)ring3_copy_to_user_image, 0);
}

static int64_t test_sealed_write(void) {
	return integration_test_platform_run_guest(&__ring3_write_code,
		incbin_sizeof(ring3_write_code), -INTERRUPT_VECTOR_PAGE_FAULT);
}

static int64_t test_nx_stack_exec(void) {
	return integration_test_platform_run_guest(&__ring3_exec_stack,
		incbin_sizeof(ring3_exec_stack), -INTERRUPT_VECTOR_PAGE_FAULT);
}

static int64_t run_self_caps(const void *image, size_t image_size) {
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		image, image_size, &process, true, NULL, false);
	if(thread_start(thread) != 0) panic("test: self-cap thread_start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	if(status == -EAGAIN) return -EAGAIN;
	return status == -EFAULT ? 0 : -EINVAL;
}

static int64_t test_self_unmap_code_return(void) {
	return run_self_caps(&__ring3_self_unmap_code,
		incbin_sizeof(ring3_self_unmap_code));
}

static int64_t test_self_protect_stack_return(void) {
	return run_self_caps(&__ring3_self_protect_stack,
		incbin_sizeof(ring3_self_protect_stack));
}

static int64_t test_mapped_cap_exit(void) {
	memory_object_t *too_large = NULL;
	if(memory_object_create((KMALLOC_MAX_OBJECT_SIZE / sizeof(page_t *) + 1)
			* MEM_4K, &too_large) != -E2BIG || too_large)
		panic("test: oversized memory metadata accepted");
	process_t *process;
	if(process_create(&process) != 0)
		panic("test: mapped-cap-exit process create failed");
	cap_handle_t handle;
	uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE;
	if(memory_capability_create(process, MEM_4K, rights, 0, &handle) != 0
			|| memory_capability_map(process, handle,
				INTEGRATION_TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: mapped-cap-exit probe prepare failed");
	if(!process_begin_exit(process, 0))
		panic("test: mapped-cap-exit begin failed");
	process_retire(process);
	int finalize_ret = process_finalize_if_quiescent(process);
	if(finalize_ret != 0 && finalize_ret != -EBUSY)
		panic("test: mapped capability prevented finalization");
	process_reap(CAP_TABLE_DEFAULT_QUOTA);
	if(process_state_load(process) != PROCESS_DEAD)
		panic("test: mapped capability finalization did not drain");
	kobject_put(&process->object);
	return 0;
}

static const integration_test_case_t tests[] = {
	{ "copy_to_user", test_copy_to_user, 1 },
	{ "sealed_write", test_sealed_write, 1 },
	{ "nx_stack_exec", test_nx_stack_exec, 1 },
	{ "self_unmap_return", test_self_unmap_code_return, 1 },
	{ "self_stack_return", test_self_protect_stack_return, 1 },
	{ "mapped_cap_exit", test_mapped_cap_exit, 1 },
};

const integration_test_suite_t integration_test_memory_suite = {
	.name = "memory",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
