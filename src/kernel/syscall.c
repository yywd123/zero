#include <kernel/syscall.h>

#include <kernel/cpu.h>
#include <kernel/clocksource.h>
#include <kernel/endpoint_capability.h>
#include <kernel/intr.h>
#include <kernel/io.h>
#include <kernel/futex.h>
#include <kernel/log.h>
#include <kernel/process.h>
#include <kernel/process_wait.h>
#include <kernel/resource_domain.h>
#include <kernel/sched.h>
#include <kernel/user_copy.h>
#include <kernel/wait_token_capability.h>

#include <mm/memory_object.h>
#include <mm/memory_capability.h>
#include <mm/memory_slice_capability.h>

#include <utils/memutils.h>
#include <utils/debug.h>

#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif

static process_t *syscall_current_process(void) {
	thread_t *thread = per_cpu->current_thread;
	return thread ? thread->process : NULL;
}

#define SYSCALL_DEBUG_WRITE_MAX 4096U

static int64_t syscall_debug_write(process_t *process, uintptr_t user_buffer,
		size_t size) {
	if(!process->bootstrap_debug_write_authorized) return -EPERM;
	if(size > SYSCALL_DEBUG_WRITE_MAX) return -E2BIG;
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
	if(user_descriptor & 7) return -EINVAL;
	syscall_thread_create_descriptor_t descriptor;
	struct {
		uint32_t size;
		uint16_t version;
		uint16_t flags;
	} header;
	int ret = copy_from_user(&header, (const void *)user_descriptor,
		sizeof(header));
	if(ret != 0) return ret;
	if(header.size < SYSCALL_THREAD_CREATE_DESCRIPTOR_V1_SIZE)
		return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.version != 1 && header.version != 2) return -EPROTONOSUPPORT;
	if(header.flags != 0) return -EINVAL;
	size_t descriptor_size = header.version == 1
		? SYSCALL_THREAD_CREATE_DESCRIPTOR_V1_SIZE
		: SYSCALL_THREAD_CREATE_DESCRIPTOR_V2_SIZE;
	if(header.size < descriptor_size) return -EINVAL;
	memset(&descriptor, 0, sizeof(descriptor));
	ret = copy_from_user(&descriptor, (const void *)user_descriptor,
		descriptor_size);
	if(ret != 0) return ret;
	if(descriptor.size != header.size || descriptor.version != header.version
			|| descriptor.flags != header.flags || descriptor.reserved0 != 0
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
		CAP_RIGHT_THREAD_START, &thread);
	if(ret == 0) ret = thread_start(thread);
	if(thread) kobject_put(&thread->object);
	return ret;
}

static int64_t syscall_thread_suspend(process_t *caller, cap_handle_t handle) {
	thread_t *thread = NULL;
	int ret = thread_capability_lookup(caller, handle,
		CAP_RIGHT_THREAD_SUSPEND, &thread);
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
		CAP_RIGHT_THREAD_SUSPEND, &thread);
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
		CAP_RIGHT_PROCESS_INSTALL_CAPABILITY, &target);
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
		CAP_RIGHT_PROCESS_MAP_MEMORY, &target);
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
		CAP_RIGHT_PROCESS_TERMINATE, &target);
	if(ret == 0 && terminating_current)
		*terminating_current = target == caller;
	if(ret == 0 && !process_begin_exit_info(target, &(process_exit_info_t) {
		.reason = SYSCALL_PROCESS_EXIT_REASON_TERMINATED,
		.flags = SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE,
		.status = exit_status,
		.winning_thread_identity = per_cpu->current_thread
			? per_cpu->current_thread->object.debug_id : 0,
	})) ret = -EALREADY;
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

static int64_t syscall_process_inspect(process_t *caller,
	cap_handle_t handle) {
	process_t *target = NULL;
	int ret = process_capability_lookup_inspect(caller, handle,
		CAP_RIGHT_PROCESS_INSPECT, &target);
	if(ret == 0) {
		switch(process_state_load(target)) {
			case PROCESS_INERT: ret = SYSCALL_PROCESS_STATE_INERT; break;
			case PROCESS_ACTIVE: ret = SYSCALL_PROCESS_STATE_ACTIVE; break;
			case PROCESS_DYING:
			case PROCESS_FINALIZING:
				ret = SYSCALL_PROCESS_STATE_TERMINATING;
				break;
			case PROCESS_DEAD: ret = SYSCALL_PROCESS_STATE_EXITED; break;
			default: ret = -EIO; break;
		}
	}
	if(target) kobject_put(&target->object);
	return ret;
}

static int syscall_process_state_abi(process_t *process, uint32_t *out_state) {
	switch(process_state_load(process)) {
		case PROCESS_INERT: *out_state = SYSCALL_PROCESS_STATE_INERT; break;
		case PROCESS_ACTIVE: *out_state = SYSCALL_PROCESS_STATE_ACTIVE; break;
		case PROCESS_DYING:
		case PROCESS_FINALIZING:
			*out_state = SYSCALL_PROCESS_STATE_TERMINATING;
			break;
		case PROCESS_DEAD: *out_state = SYSCALL_PROCESS_STATE_EXITED; break;
		default: return -EIO;
	}
	return 0;
}

static int64_t syscall_clock_monotonic(void) {
	uint64_t now;
	if(!clocksource_ns_checked(&now) || now > INT64_MAX) return -EOVERFLOW;
	return (int64_t)now;
}

static int64_t syscall_process_inspect_v2(process_t *caller,
		cap_handle_t handle, uintptr_t user_descriptor) {
	if(user_descriptor & 7) return -EINVAL;
	syscall_process_inspect_v2_descriptor_t descriptor;
	int ret = copy_from_user(&descriptor, (const void *)user_descriptor,
		sizeof(descriptor));
	if(ret != 0) return ret;
	if(descriptor.size < SYSCALL_PROCESS_INSPECT_V2_DESCRIPTOR_V1_SIZE)
		return -EINVAL;
	if(descriptor.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(descriptor.version != SYSCALL_PROCESS_INSPECT_V2_DESCRIPTOR_VERSION)
		return -EPROTONOSUPPORT;
	if(descriptor.flags != 0 || descriptor.reserved0 != 0
			|| descriptor.reserved1 != 0 || descriptor.reserved2[0] != 0
			|| descriptor.reserved2[1] != 0 || descriptor.reserved2[2] != 0)
		return -EINVAL;

	process_t *target = NULL;
	ret = process_capability_lookup_inspect(caller, handle,
		CAP_RIGHT_PROCESS_INSPECT, &target);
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
		CAP_RIGHT_THREAD_TERMINATE, &thread);
	if(ret == 0 && terminating_current)
		*terminating_current = thread == per_cpu->current_thread;
	if(ret == 0) ret = thread_terminate(thread);
	if(thread) kobject_put(&thread->object);
	return ret;
}

static int64_t syscall_thread_inspect(process_t *caller,
	cap_handle_t handle) {
	thread_t *thread = NULL;
	int ret = thread_capability_lookup_inspect(caller, handle,
		CAP_RIGHT_THREAD_INSPECT, &thread);
	if(ret == 0) {
		switch(thread_state_load(thread)) {
			case THREAD_INERT: ret = SYSCALL_THREAD_STATE_INERT; break;
			case THREAD_READY: ret = SYSCALL_THREAD_STATE_RUNNABLE; break;
			case THREAD_RUNNING: ret = SYSCALL_THREAD_STATE_RUNNING; break;
			case THREAD_BLOCKED: ret = SYSCALL_THREAD_STATE_BLOCKED; break;
			case THREAD_SUSPENDED: ret = SYSCALL_THREAD_STATE_SUSPENDED; break;
			case THREAD_EXITED:
			case THREAD_DEAD:
				ret = SYSCALL_THREAD_STATE_EXITED;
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
	if(!process) {
		frame->regs.rax = (uint64_t)-ESRCH;
		return frame;
	}
#ifdef QEMU_INTEGRATION_TEST
	if(integration_test_syscall_override(frame)) return frame;
#endif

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
			return thread_exit_current_from_interrupt(frame);
		case SYSCALL_PROCESS_EXIT: {
			thread_t *thread = per_cpu->current_thread;
			if(!thread || !thread->process)
				return thread_exit_current_from_interrupt(frame);
			process_begin_exit_info(thread->process, &(process_exit_info_t) {
				.reason = SYSCALL_PROCESS_EXIT_REASON_NORMAL,
				.status = (int64_t)frame->regs.rdi,
				.winning_thread_identity = thread->object.debug_id,
			});
			sched_terminate_process_threads(thread->process);
			return thread_exit_current_from_interrupt(frame);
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
		case SYSCALL_PROCESS_CREATE:
			frame->regs.rax = (uint64_t)-EPERM;
			break;
		case SYSCALL_PROCESS_START:
			/* Permanently reserved legacy slot; it does not consult authority. */
			frame->regs.rax = (uint64_t)-ENOTSUP;
			break;
		case SYSCALL_THREAD_CREATE:
			frame->regs.rax = syscall_thread_create(process, frame->regs.rdi);
			break;
		case SYSCALL_THREAD_START:
			frame->regs.rax = syscall_thread_start(process, frame->regs.rdi);
			break;
		case SYSCALL_THREAD_SUSPEND:
			frame->regs.rax = syscall_thread_suspend(process, frame->regs.rdi);
			break;
		case SYSCALL_THREAD_RESUME:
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
		case SYSCALL_MEMORY_MAP_PROCESS:
			frame->regs.rax = syscall_memory_map_process(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10);
			break;
		case SYSCALL_PROCESS_TERMINATE: {
			bool terminating_current;
			frame->regs.rax = syscall_process_terminate(process, frame->regs.rdi,
				frame->regs.rsi, &terminating_current);
			if((int64_t)frame->regs.rax == 0 && terminating_current)
				return thread_exit_current_from_interrupt(frame);
			break;
		}
		case SYSCALL_PROCESS_INSPECT:
			frame->regs.rax = syscall_process_inspect(process, frame->regs.rdi);
			break;
		case SYSCALL_THREAD_TERMINATE: {
			bool terminating_current;
			frame->regs.rax = syscall_thread_terminate(process, frame->regs.rdi,
				&terminating_current);
			if((int64_t)frame->regs.rax == 0 && terminating_current)
				return thread_exit_current_from_interrupt(frame);
			break;
		}
		case SYSCALL_THREAD_INSPECT:
			frame->regs.rax = syscall_thread_inspect(process, frame->regs.rdi);
			break;
		case SYSCALL_MEMORY_SLICE_CREATE:
			frame->regs.rax = memory_slice_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case SYSCALL_ENDPOINT_CREATE:
			frame->regs.rax = endpoint_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case SYSCALL_ENDPOINT_SEND:
			frame->regs.rax = endpoint_capability_send_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_ENDPOINT_RECEIVE:
			frame->regs.rax = endpoint_capability_receive_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_ENDPOINT_SHUTDOWN:
			frame->regs.rax = endpoint_capability_shutdown(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_ENDPOINT_INSPECT:
			frame->regs.rax = endpoint_capability_inspect_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_WAIT_TOKEN_CREATE:
			frame->regs.rax = wait_token_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case SYSCALL_WAIT_CANCEL:
			frame->regs.rax = wait_token_capability_cancel(process,
				frame->regs.rdi);
			break;
		case SYSCALL_FUTEX_WAIT:
			frame->regs.rax = futex_wait_syscall(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10,
				frame->regs.r8, frame->regs.r9);
			break;
		case SYSCALL_FUTEX_WAKE:
			frame->regs.rax = futex_wake_syscall(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx);
			break;
		case SYSCALL_RESOURCE_DOMAIN_CREATE:
			frame->regs.rax = resource_domain_capability_create_syscall(process,
				frame->regs.rdi);
			break;
		case SYSCALL_PROCESS_CREATE_V2:
			frame->regs.rax = process_capability_create_v2_syscall(process,
				frame->regs.rdi);
			break;
		case SYSCALL_PROCESS_WAIT:
			frame->regs.rax = process_wait_syscall(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case SYSCALL_CLOCK_MONOTONIC:
			frame->regs.rax = syscall_clock_monotonic();
			break;
		case SYSCALL_PROCESS_INSPECT_V2:
			frame->regs.rax = syscall_process_inspect_v2(process, frame->regs.rdi,
				frame->regs.rsi);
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
