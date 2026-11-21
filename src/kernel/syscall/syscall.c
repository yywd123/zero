#include <kernel/syscall.h>

#include <kernel/cpu.h>
#include <kernel/clocksource.h>
#include <kernel/call_capability.h>
#include <kernel/device_discovery_capability.h>
#include <kernel/device_publish.h>
#include <kernel/device_claim.h>
#include <kernel/device_catalog_bootstrap.h>
#include <kernel/endpoint_capability.h>
#include <kernel/intr.h>
#include <kernel/io.h>
#include <kernel/futex.h>
#include <kernel/firmware_window.h>
#include <kernel/pci_window.h>
#include <kernel/log.h>
#include <kernel/panic.h>
#include <kernel/process.h>
#include <kernel/resource_grant_object.h>
#include <kernel/resource_grant_pio.h>
#include <kernel/process_wait.h>
#include <kernel/quota_domain.h>
#include <kernel/sched.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_copy.h>
#include <kernel/wait_token_capability.h>
#include <kernel/waitset_capability.h>

#include <mm/memory_object.h>
#include <kernel/memory_capability.h>
#include <kernel/memory_slice_capability.h>
#include <kernel/integration_test.h>

#include <utils/memutils.h>
#include <kernel/panic.h>

#include <zero/experimental/device.h>
#include <zero/experimental/resource_grant.h>
#include <zero/experimental/pci_window.h>

static process_t *syscall_current_process(void) {
	thread_t *thread = per_cpu->current_thread;
	return thread ? thread->process : NULL;
}

#define DEBUG_WRITE_MAX 4096U

static int64_t syscall_debug_write(process_t *process, uintptr_t user_buffer,
		size_t size) {
	if(!process->bootstrap_debug_write_authorized) return -EPERM;
	if(size > DEBUG_WRITE_MAX) return -E2BIG;
	char buffer[128];
	size_t copied = 0;
	while(copied < size) {
		size_t chunk = size - copied;
		if(chunk > sizeof(buffer) - 1) chunk = sizeof(buffer) - 1;
		int ret = copy_from_user(buffer, (const void *)(user_buffer + copied),
			chunk);
		if(ret != 0) return ret;
		buffer[chunk] = '\0';
		printk("%s", buffer);
		copied += chunk;
	}
	return (int64_t)size;
}

static int64_t syscall_cap_duplicate(process_t *process, cap_handle_t source,
	uint64_t rights, uint32_t flags) {
	cap_handle_t result;
	int ret = capability_duplicate(&process->capabilities, source,
		rights, flags, &result);
	return ret == 0 ? (int64_t)result : ret;
}

static int64_t syscall_memory_create(process_t *process, size_t size,
	uint64_t rights, uint32_t flags) {
	cap_handle_t result;
	int ret = memory_capability_create(process, size, rights, flags, &result);
	return ret == 0 ? (int64_t)result : ret;
}

static int64_t syscall_thread_create(process_t *process,
	uintptr_t user_descriptor) {
	zero_experimental_construction_thread_create_request_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_CREATE_REQUEST_SIZE,
		ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0
			|| descriptor.reserved1 != 0)
		return -EINVAL;
	thread_start_context_t context = {
		.instruction_pointer = (uintptr_t)descriptor.instruction_pointer,
		.stack_pointer = (uintptr_t)descriptor.stack_pointer,
		.stack_base = (uintptr_t)descriptor.stack_base,
		.stack_size = (size_t)descriptor.stack_size,
		.initial_argument0 = descriptor.initial_argument0,
		.initial_argument1 = descriptor.initial_argument1,
		.fs_base = (uintptr_t)descriptor.fs_base,
	};
	if((uint64_t)context.instruction_pointer != descriptor.instruction_pointer
			|| (uint64_t)context.stack_pointer != descriptor.stack_pointer
			|| (uint64_t)context.stack_base != descriptor.stack_base
			|| (uint64_t)context.stack_size != descriptor.stack_size
			|| (uint64_t)context.fs_base != descriptor.fs_base)
		return -ERANGE;
	cap_handle_t result;
	ret = thread_capability_create(process, (cap_handle_t)descriptor.process,
		&context, descriptor.rights,
		descriptor.capability_flags, &result);
	return ret == 0 ? (int64_t)result : ret;
}

static int64_t syscall_thread_start(process_t *caller, cap_handle_t handle) {
	thread_t *thread = NULL;
	int ret = thread_capability_lookup(caller, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START, &thread);
	if(ret == 0) ret = thread_start(thread);
	if(thread) kobject_put(&thread->object);
	return ret;
}

static int64_t syscall_thread_suspend(process_t *caller, cap_handle_t handle) {
	thread_t *thread = NULL;
	int ret = thread_capability_lookup(caller, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND, &thread);
	thread_suspend_token_t token;
	bool suspending_current = thread && thread == per_cpu->current_thread;
	if(ret == 0) ret = thread_suspend(thread, &token);
	if(thread) kobject_put(&thread->object);
	if(ret == 0 && suspending_current) sched_yield();
	return ret == 0 ? (int64_t)token : ret;
}

static int64_t syscall_thread_resume(process_t *caller, cap_handle_t handle,
	thread_suspend_token_t token) {
	thread_t *thread = NULL;
	int ret = thread_capability_lookup(caller, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND, &thread);
	if(ret == 0) ret = thread_resume(thread, token);
	if(thread) kobject_put(&thread->object);
	return ret;
}

static int64_t syscall_cap_transfer(process_t *caller, cap_handle_t source,
	cap_handle_t target_process_handle, uint64_t rights, uint32_t flags,
	uint16_t expected_object_type, bool move) {
	if(expected_object_type > KOBJECT_TYPE_LAST) return -EINVAL;
	kobject_t *source_object = NULL;
	int ret = 0;
	if(expected_object_type != 0) {
		ret = capability_lookup(&caller->capabilities, source,
			(kobject_type_t)expected_object_type, rights, &source_object);
		if(source_object) kobject_put(source_object);
		if(ret != 0) return ret;
	}
	process_t *target = NULL;
	ret = process_capability_lookup(caller, target_process_handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY, &target);
	cap_handle_t result = CAP_HANDLE_INVALID;
	if(ret == 0) {
		ret = move
			? capability_move(&caller->capabilities, source,
				&target->capabilities, rights, flags, &result)
			: capability_derive(&caller->capabilities, source,
				&target->capabilities, rights, flags, &result);
	}
	if(target) kobject_put(&target->object);
	return ret == 0 ? (int64_t)result : ret;
}

static int64_t syscall_memory_map_process(process_t *caller,
	cap_handle_t memory_handle, cap_handle_t process_handle,
	uintptr_t vaddr, uint32_t protections) {
	process_t *target = NULL;
	int ret = process_capability_lookup(caller, process_handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY, &target);
	if(ret == 0) ret = memory_capability_map_process(caller, memory_handle,
		target, vaddr, protections);
	if(target) kobject_put(&target->object);
	return ret;
}

static int64_t syscall_process_terminate(process_t *caller,
	cap_handle_t handle, int64_t exit_status, bool *terminating_current) {
	if(terminating_current) *terminating_current = false;
	process_t *target = NULL;
	int ret = process_capability_lookup(caller, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE, &target);
	if(ret == 0 && terminating_current)
		*terminating_current = target == caller;
	if(ret == 0 && !sched_process_exit_info(target, &(process_exit_info_t) {
		.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED,
		.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE,
		.status = exit_status,
		.winning_thread_identity = per_cpu->current_thread
			? per_cpu->current_thread->object.debug_id : 0,
	}, (root_main_event_t){ .source = ROOT_MAIN_PROCESS_TERMINATE,
		.status_known = true, .status = exit_status })) ret = -EALREADY;
	if(ret == 0) sched_terminate_process_threads(target);
	if(ret == 0 && atomic_load(&target->thread_count, ATOMIC_ACQUIRE) == 0) {
		ret = process_finalize_if_quiescent(target);
		/* 退出已被接受；尚存的 bounded operation 会在释放时重新提交回收。 */
		if(ret == -EBUSY) {
			process_retire(target);
			ret = 0;
		}
	}
	if(target) kobject_put(&target->object);
	return ret;
}

static int syscall_process_state_abi(process_t *process, uint32_t *out_state) {
	switch(process_state_load(process)) {
		case PROCESS_INERT:
			*out_state = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT;
			break;
		case PROCESS_ACTIVE:
			*out_state = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_ACTIVE;
			break;
		case PROCESS_DYING:
		case PROCESS_FINALIZING:
			*out_state = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_TERMINATING;
			break;
		case PROCESS_DEAD:
			*out_state = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_EXITED;
			break;
		default: return -EIO;
	}
	return 0;
}

static int64_t syscall_clock_monotonic(void) {
	uint64_t now;
	if(!clocksource_ns_checked(&now) || now > INT64_MAX) return -EOVERFLOW;
	return (int64_t)now;
}

static int64_t syscall_process_inspect(process_t *caller,
		cap_handle_t handle, uintptr_t user_descriptor) {
	if(user_descriptor & 7) return -EINVAL;
	zero_experimental_construction_process_inspect_descriptor_t descriptor;
	int ret = copy_from_user(&descriptor, (const void *)user_descriptor,
		sizeof(descriptor));
	if(ret != 0) return ret;
	if(descriptor.size
			< ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_INSPECT_DESCRIPTOR_SIZE)
		return -EINVAL;
	if(descriptor.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(descriptor.version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH)
		return -EABIEPOCH;
	if(descriptor.flags != 0 || descriptor.reserved0 != 0
			|| descriptor.reserved1 != 0 || descriptor.reserved2[0] != 0
			|| descriptor.reserved2[1] != 0 || descriptor.reserved2[2] != 0)
		return -EINVAL;

	process_t *target = NULL;
	ret = process_capability_lookup_inspect(caller, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT, &target);
	if(ret == 0) ret = syscall_process_state_abi(target, &descriptor.state);
	if(ret == 0) {
		descriptor.process_identity = target->address_space.identity;
		descriptor.audit_cookie = target->audit_cookie;
		ret = copy_to_user((void *)user_descriptor, &descriptor,
			sizeof(descriptor));
	}
	if(target) kobject_put(&target->object);
	return ret;
}

static int64_t syscall_thread_terminate(process_t *caller,
	cap_handle_t handle, bool *terminating_current) {
	if(terminating_current) *terminating_current = false;
	thread_t *thread = NULL;
	int ret = thread_capability_lookup(caller, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE, &thread);
	if(ret == 0 && terminating_current)
		*terminating_current = thread == per_cpu->current_thread;
	if(ret == 0) ret = thread_terminate_event(thread,
		(root_main_event_t){ .source = ROOT_MAIN_THREAD_TERMINATE });
	if(thread) kobject_put(&thread->object);
	return ret;
}

static int64_t syscall_thread_inspect(process_t *caller,
	cap_handle_t handle) {
	thread_t *thread = NULL;
	int ret = thread_capability_lookup_inspect(caller, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT, &thread);
	if(ret == 0) {
		switch(thread_state_load(thread)) {
			case THREAD_INERT:
				ret = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_INERT;
				break;
			case THREAD_READY:
				ret = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNABLE;
				break;
			case THREAD_RUNNING:
				ret = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNING;
				break;
			case THREAD_BLOCKED:
				ret = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_BLOCKED;
				break;
			case THREAD_SUSPENDED:
				ret = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED;
				break;
			case THREAD_EXITED:
			case THREAD_DEAD:
				ret = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_EXITED;
				break;
			default: ret = -EIO; break;
		}
	}
	if(thread) kobject_put(&thread->object);
	return ret;
}

static struct intr_regs_frame *syscall_handler(
	struct intr_regs_frame *frame, void *data
) {
	(void)data;
	if(!interrupt_frame_from_user(frame)) {
		frame->regs.rax = (uint64_t)-EPERM;
		return frame;
	}
	process_t *process = syscall_current_process();
	/* 从用户态进入的 syscall 必然属于某个进程。current_process 为 NULL 时该 frame 也无法
	 * 合法返回用户态（intr.c 的 user-return 校验会判 USER_RETURN_INVALID），所以这里直接
	 * fail-stop，而不是把它伪装成可以恢复的错误传回用户态。
	 * 用 panic() 而不是 assert()：后者在非 DEBUG 构建被展开为空，会让 rax 保留 syscall 号
	 * 并当成功值返回。本终止不属于 KARCH-010 的 system terminal 语义。 */
	if(!process) panic("syscall: user frame without a current process");
	if(INTEGRATION_HOOK_SYSCALL_OVERRIDE(frame)) return frame;

	switch(frame->regs.rax) {
		case SYSCALL_DEBUG_WRITE:
			frame->regs.rax = syscall_debug_write(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case SYSCALL_THREAD_YIELD:
			frame->regs.rax = 0;
			sched_yield();
			break;
		case SYSCALL_THREAD_EXIT:
			return thread_exit_current_from_interrupt(frame,
				(root_main_event_t){ .source = ROOT_MAIN_THREAD_EXIT });
		case SYSCALL_PROCESS_EXIT: {
			thread_t *thread = per_cpu->current_thread;
			if(!thread || !thread->process)
				return thread_exit_current_from_interrupt(frame, (root_main_event_t){0});
			sched_process_exit_info(thread->process, &(process_exit_info_t) {
				.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL,
				.status = (int64_t)frame->regs.rdi,
				.winning_thread_identity = thread->object.debug_id,
			}, (root_main_event_t){ .source = ROOT_MAIN_PROCESS_EXIT,
				.status_known = true, .status = (int64_t)frame->regs.rdi });
			sched_terminate_process_threads(thread->process);
			return thread_exit_current_from_interrupt(frame, (root_main_event_t){0});
			}
		case SYSCALL_CAP_CLOSE:
			frame->regs.rax = capability_close(&process->capabilities,
				frame->regs.rdi);
			break;
		case SYSCALL_CAP_DUPLICATE:
			frame->regs.rax = syscall_cap_duplicate(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx);
			break;
		case SYSCALL_CAP_REVOKE:
			frame->regs.rax = capability_revoke(&process->capabilities,
				frame->regs.rdi);
			break;
		case SYSCALL_MEMORY_CREATE:
			frame->regs.rax = syscall_memory_create(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx);
			break;
		case SYSCALL_MEMORY_MAP:
			frame->regs.rax = memory_capability_map(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE:
			frame->regs.rax = syscall_thread_create(process, frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START:
			frame->regs.rax = syscall_thread_start(process, frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND:
			frame->regs.rax = syscall_thread_suspend(process, frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME:
			frame->regs.rax = syscall_thread_resume(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case SYSCALL_MEMORY_UNMAP:
			frame->regs.rax = memory_capability_unmap(process, frame->regs.rdi);
			break;
		case SYSCALL_MEMORY_PROTECT:
			frame->regs.rax = memory_capability_protect(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case SYSCALL_MEMORY_SEAL:
			frame->regs.rax = memory_capability_seal(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10);
			break;
		case SYSCALL_CAP_DERIVE:
			frame->regs.rax = syscall_cap_transfer(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10,
				frame->regs.r8, false);
			break;
		case SYSCALL_CAP_MOVE:
			frame->regs.rax = syscall_cap_transfer(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10,
				frame->regs.r8, true);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS:
			frame->regs.rax = syscall_memory_map_process(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE: {
			bool terminating_current;
			frame->regs.rax = syscall_process_terminate(process, frame->regs.rdi,
				frame->regs.rsi, &terminating_current);
			if((int64_t)frame->regs.rax == 0 && terminating_current)
				return thread_exit_current_from_interrupt(frame, (root_main_event_t){0});
			break;
		}
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE: {
			bool terminating_current;
			frame->regs.rax = syscall_thread_terminate(process, frame->regs.rdi,
				&terminating_current);
			if((int64_t)frame->regs.rax == 0 && terminating_current)
				return thread_exit_current_from_interrupt(frame,
					(root_main_event_t){ .source = ROOT_MAIN_THREAD_TERMINATE });
			break;
		}
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT:
			frame->regs.rax = syscall_thread_inspect(process, frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE:
			frame->regs.rax = memory_slice_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE:
			frame->regs.rax = endpoint_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND:
			frame->regs.rax = endpoint_capability_send_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE:
			frame->regs.rax = endpoint_capability_receive_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN:
			frame->regs.rax = endpoint_capability_shutdown(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT:
			frame->regs.rax = endpoint_capability_inspect_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_CALL_SYSCALL_SUBMIT:
			frame->regs.rax = call_capability_submit_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_CALL_SYSCALL_RECEIVE:
			frame->regs.rax = call_capability_receive_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_CALL_SYSCALL_REPLY:
			frame->regs.rax = call_capability_reply_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ:
			frame->regs.rax = call_capability_completion_read_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_CALL_SYSCALL_CANCEL:
			frame->regs.rax = call_capability_cancel_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE:
			frame->regs.rax = wait_token_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL:
			frame->regs.rax = wait_token_capability_cancel(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT:
			frame->regs.rax = futex_wait_syscall(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10,
				frame->regs.r8, frame->regs.r9);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE:
			frame->regs.rax = futex_wake_syscall(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_QUOTA_DOMAIN_CREATE:
			frame->regs.rax = quota_domain_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE:
			frame->regs.rax = process_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT:
			frame->regs.rax = process_wait_syscall(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_CREATE:
			frame->regs.rax = waitset_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_ADD:
			frame->regs.rax = waitset_capability_add_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_DELETE:
			frame->regs.rax = waitset_capability_delete_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_WAIT:
			frame->regs.rax = waitset_capability_wait_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_CLOCK_MONOTONIC:
			frame->regs.rax = syscall_clock_monotonic();
			break;
		case ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT:
			frame->regs.rax = syscall_process_inspect(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PUBLISH:
			frame->regs.rax = device_publish_syscall(process,
				(cap_handle_t)frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_SCAN:
			frame->regs.rax = device_discovery_catalog_scan_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_SCAN_NEXT:
			frame->regs.rax = device_discovery_scan_next_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_DESCRIBE:
			frame->regs.rax = device_discovery_view_describe_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_REVALIDATE:
			frame->regs.rax = device_discovery_view_revalidate_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_PROPOSE:
			frame->regs.rax = device_claim_propose_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8, frame->regs.r9);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PROPOSAL_DESCRIBE:
			frame->regs.rax = device_claim_proposal_describe_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_OPEN:
			frame->regs.rax = device_claim_receipt_open_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_READ:
			frame->regs.rax = device_claim_receipt_state_read_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_WAIT:
			frame->regs.rax = device_claim_state_wait_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_FORGET:
			frame->regs.rax = device_claim_receipt_forget_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_COMMIT:
			frame->regs.rax = device_claim_commit_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_MAP:
			frame->regs.rax = device_claim_mmio_map_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_UNMAP:
			frame->regs.rax = device_claim_mmio_unmap_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_ROOT_OPEN:
			frame->regs.rax = resource_grant_root_open_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_CREATE:
			frame->regs.rax = resource_grant_create_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_DESCRIBE:
			frame->regs.rax = resource_grant_describe_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_INSTALL:
			frame->regs.rax = resource_grant_install_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_RELEASE:
			frame->regs.rax = resource_grant_release_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_OPEN:
			frame->regs.rax = device_catalog_bootstrap_open(process);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_STATE_READ:
			frame->regs.rax = device_claim_control_state_read_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_REVOKE:
			frame->regs.rax = device_claim_control_revoke_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_BUNDLE_DESCRIBE:
			frame->regs.rax = device_claim_bundle_describe_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_READ:
			frame->regs.rax = resource_grant_pio_read(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_WRITE:
			frame->regs.rax = resource_grant_pio_write(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10);
			break;
		case ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_MMIO_MAP:
			frame->regs.rax = resource_grant_mmio_map_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_MMIO_UNMAP:
			frame->regs.rax = resource_grant_mmio_unmap_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ARM:
			frame->regs.rax = resource_grant_irq_arm_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_WAIT:
			frame->regs.rax = resource_grant_irq_wait_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_DELIVERY_READ:
			frame->regs.rax = resource_grant_irq_delivery_read_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ACK:
			frame->regs.rax = resource_grant_irq_ack_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10);
			break;
		case ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_MASK:
			frame->regs.rax = resource_grant_irq_mask_syscall(process,
				frame->regs.rdi);
			break;
		case ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_DESCRIBE:
			frame->regs.rax = firmware_window_describe_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8);
			break;
		case ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_MAP:
			frame->regs.rax = firmware_window_map_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8, frame->regs.r9);
			break;
		case ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_UNMAP:
			frame->regs.rax = firmware_window_unmap_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx);
			break;
		case ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_OPEN:
			frame->regs.rax = pci_window_open_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx);
			break;
		case ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_DESCRIBE:
			frame->regs.rax = pci_window_describe_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10);
			break;
		case ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_MAP:
			frame->regs.rax = pci_window_map_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx,
				frame->regs.r10, frame->regs.r8);
			break;
		case ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_UNMAP:
			frame->regs.rax = pci_window_unmap_syscall(process,
				frame->regs.rdi, frame->regs.rsi, frame->regs.rdx);
			break;
		default:
			frame->regs.rax = (uint64_t)-ENOSYS;
			break;
	}

	return frame;
}

void syscall_init(void) {
	futex_init();
	if(intr_register_handler(SYSCALL_VECTOR, syscall_handler, NULL) != 0)
		panic("syscall: failed to register syscall vector");
}
