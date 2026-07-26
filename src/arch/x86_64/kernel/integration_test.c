#include <kernel/integration_test.h>

#ifdef QEMU_INTEGRATION_TEST

#include <kernel/clocksource.h>
#include <kernel/capability.h>
#include <kernel/console.h>
#include <kernel/cpu.h>
#include <kernel/intr.h>
#include <kernel/io.h>
#include <kernel/endpoint.h>
#include <kernel/endpoint_capability.h>
#include <kernel/futex.h>
#include <kernel/log.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/wqueue.h>
#include <kernel/syscall.h>
#include <kernel/user_copy.h>
#include <kernel/wait_token.h>
#include <service/registry_v1.h>

#include <mm/buddy.h>
#include <mm/kmalloc.h>
#include <mm/memory_capability.h>
#include <mm/memory_object.h>
#include <mm/memory_slice_capability.h>
#include <mm/slub.h>
#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/memutils.h>

#define TEST_CODE_VADDR 0x0000000000400000ULL
#define TEST_REMAP_PROBE_VADDR 0x0000000000600000ULL
#define TEST_REMAP_RESULT_VADDR 0x0000000000610000ULL
#define TEST_STACK_PAGES 4
#define TEST_STACK_BASE (USER_VADDR_MAX - TEST_STACK_PAGES * MEM_4K)
#define TEST_STACK_ALIGNMENT 16

#define TEST_ITERATIONS QEMU_TEST_ITERATIONS
#define TEST_WATCHDOG_TIMEOUT (5 * TIME_1S)
#define TEST_REAPER_BUDGET 8

#define QEMU_DEBUG_EXIT_PORT 0xf4
#define QEMU_TEST_PASS 0
#define QEMU_TEST_FAIL 1
#define QEMU_TEST_TIMEOUT 2
#define QEMU_SYSCALL_ABI_PROBE 0x7ffffffeU
#define QEMU_SYSCALL_ABI_PROBE_RESULT 0x5a17c0deU
#define QEMU_COPY_TO_USER_PROBE 0x7ffffffdU
#define QEMU_COPY_TO_USER_PROBE_VALUE 0xa5U
#define QEMU_MONOTONIC_NS_PROBE 0x7ffffffcU
#define DEBUG_WRITE_MAX 4096

#define BOOTSTRAP_DESCRIPTOR_VERSION 1

typedef struct bootstrap_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uintptr_t entry;
	uintptr_t stack_pointer;
	uintptr_t stack_base;
	size_t stack_size;
} bootstrap_descriptor_t;

incbin_extern(ring3_smoke);
incbin_extern(ring3_fault);
incbin_extern(ring3_write_code);
incbin_extern(ring3_exec_stack);
incbin_extern(ring3_ud);
incbin_extern(ring3_gp);
incbin_extern(ring3_thread_exit);
incbin_extern(ring3_spin);
incbin_extern(ring3_self_unmap_code);
incbin_extern(ring3_self_protect_stack);
incbin_extern(ring3_wait_hook);
incbin_extern(ring3_phase3_nonblocking);
incbin_extern(ring3_futex_abi);
incbin_extern(ring3_futex_wait);
incbin_extern(ring3_futex_result);
incbin_extern(ring3_futex_remap);
incbin_extern(ring3_endpoint_wait);
incbin_extern(ring3_phase4_broker);
incbin_extern(ring3_thread_v2_tls);
incbin_extern(ring3_process_wait);
incbin_extern(ring3_process_wait_block);

static memory_object_t *test_map_control_page(process_t *process,
	volatile uint64_t **out_words);
static void wait_until_thread_blocked(thread_t *thread);
static void copy_image_to_memory_object(memory_object_t *object,
	const void *source, size_t size);

extern char __end_ring3_copy_to_user;
[[gnu::used, gnu::naked]] static void ring3_copy_to_user_image(void) {
	asm volatile(
		".incbin \"src/arch/x86_64/bin/ring3_copy_to_user.bin\"\n"
		".global __end_ring3_copy_to_user\n"
		"__end_ring3_copy_to_user:\n");
}

typedef enum {
	WAIT_HOOK_NONE,
	WAIT_HOOK_READER,
	WAIT_HOOK_WRITER,
	WAIT_HOOK_REGISTRATION_EARLY_WAKE,
	WAIT_HOOK_TOKEN_CANCEL,
	WAIT_HOOK_TOKEN_TERMINATE,
} wait_hook_action_t;

static volatile uint32_t g_wait_hook_action;
static wq_id_t g_wait_hook_queue;
static ipcbuf_handle_t g_wait_hook_value;
static ranked_spinlock_t g_registration_wait_lock =
	RANKED_SPINLOCK_INITIALIZER(LOCK_RANK_WAIT_QUEUE,
		"test_registration_wait");
static wait_token_object_t *volatile g_registration_wait_token;
static thread_t *volatile g_formal_wait_callback_thread;
static volatile uint32_t g_formal_wait_callback_kind;
static volatile uint32_t g_formal_wait_callback_fired;

static bool integration_test_thread_yield_override(int64_t *result) {
	wait_hook_action_t action = atomic_load(&g_wait_hook_action,
		ATOMIC_ACQUIRE);
	if(action == WAIT_HOOK_NONE) return false;

	if(action == WAIT_HOOK_READER) {
		ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
		*result = wq_dequeue(g_wait_hook_queue, WQ_WAIT_BLOCKING, &value);
		return true;
	}
	if(action == WAIT_HOOK_WRITER) {
		*result = wq_enqueue(g_wait_hook_queue, g_wait_hook_value,
			WQ_WAIT_BLOCKING);
		return true;
	}
	if(action == WAIT_HOOK_REGISTRATION_EARLY_WAKE) {
		uint64_t generation;
		int ret = sched_wait_prepare_current(&generation);
		if(ret != 0) {
			*result = ret;
			return true;
		}
		irq_flags_t irq_flags = ranked_spinlock_acquire(
			&g_registration_wait_lock);
		thread_t *current = per_cpu->current_thread;
		if(!sched_wait_arm_and_block_locked(generation)
				|| !sched_wait_win(current, generation, WAIT_RESULT_CONDITION)
				|| !sched_wait_wake(current, generation)
				|| !sched_wait_wake(current, generation))
			panic("test: registration early wake protocol failed");
		ranked_spinlock_release(&g_registration_wait_lock, irq_flags);
		sched_yield();
		*result = sched_wait_finish_current(generation);
		return true;
	}
	if(action == WAIT_HOOK_TOKEN_CANCEL || action == WAIT_HOOK_TOKEN_TERMINATE) {
		wait_token_object_t *token = NULL;
		int ret = wait_token_object_create(&token);
		if(ret == 0) ret = wait_token_object_bind(token);
		uint64_t generation = 0;
		if(ret == 0) ret = sched_wait_prepare_current(&generation);
		if(ret == 0) ret = sched_wait_link_token_current(generation, token);
		if(ret != 0) {
			if(generation != 0) (void)sched_wait_abort_current(generation);
			if(token) wait_token_object_put(token);
			*result = ret;
			return true;
		}
		if(action == WAIT_HOOK_TOKEN_CANCEL && !kobject_try_get(&token->object))
			panic("test: failed to retain cancellation token");
		atomic_store(&g_registration_wait_token, token, ATOMIC_RELEASE);
		irq_flags_t irq_flags = ranked_spinlock_acquire(
			&g_registration_wait_lock);
		if(!sched_wait_arm_and_block_locked(generation))
			panic("test: token wait failed to arm");
		ranked_spinlock_release(&g_registration_wait_lock, irq_flags);
		sched_yield();
		*result = sched_wait_finish_current(generation);
		wait_token_object_put(token);
		return true;
	}
	*result = -EINVAL;
	return true;
}

static int64_t integration_test_debug_write(uintptr_t user_buffer,
		size_t size) {
	if(size > DEBUG_WRITE_MAX) return -E2BIG;
	if(size == 0) return 0;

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

bool integration_test_syscall_override(struct intr_regs_frame *frame) {
	if(frame->regs.rax == SYSCALL_DEBUG_WRITE) {
		frame->regs.rax = integration_test_debug_write(
			frame->regs.rdi, frame->regs.rsi);
		return true;
	}
	if(frame->regs.rax == SYSCALL_THREAD_YIELD) {
		int64_t result;
		if(!integration_test_thread_yield_override(&result)) return false;
		frame->regs.rax = result;
		return true;
	}
	if(frame->regs.rax == QEMU_COPY_TO_USER_PROBE) {
		const uint8_t value = QEMU_COPY_TO_USER_PROBE_VALUE;
		frame->regs.rax = copy_to_user((void *)frame->regs.rdi, &value,
			sizeof(value));
		return true;
	}
	if(frame->regs.rax == QEMU_MONOTONIC_NS_PROBE) {
		frame->regs.rax = clocksource_ns();
		return true;
	}
	if(frame->regs.rax != QEMU_SYSCALL_ABI_PROBE) return false;
	frame->regs.rax = frame->regs.rdi == 0x1111111111111111ULL
		&& frame->regs.rsi == 0x2222222222222222ULL
		&& frame->regs.rdx == 0x3333333333333333ULL
		&& frame->regs.r10 == 0x4444444444444444ULL
		&& frame->regs.r8 == 0x5555555555555555ULL
		&& frame->regs.r9 == 0x6666666666666666ULL
		? QEMU_SYSCALL_ABI_PROBE_RESULT : (uint64_t)-EINVAL;
	return true;
}

[[noreturn]] void integration_test_panic_exit(void) {
	io_write32(QEMU_DEBUG_EXIT_PORT, 3);
	while(1) asm volatile("hlt");
}

static volatile uint64_t g_inject_sequence;
static volatile uint32_t g_current_iteration;
static volatile uint32_t g_current_test_index;
static volatile uint32_t g_current_order_hash;
static const char *volatile g_current_test_name;
static process_t *volatile g_commit_exit_process;
static volatile uint32_t g_commit_exit_seen;
static volatile uint32_t g_last_release_reap_armed;
static volatile uint32_t g_last_release_reap_seen;
static volatile uint32_t g_thread_create_fault;
static volatile uint32_t g_phase4_fault_hits;
static registry_v1_t g_phase4_registry;
static struct {
	registry_v1_publish_descriptor_t descriptor;
	registry_v1_property_record_t properties[REGISTRY_V1_PROPERTY_MAX];
} g_phase4_publish_descriptor;
static registry_v1_dispatch_output_t g_phase4_dispatch_output;
static uint8_t g_phase4_wire_message[REGISTRY_V1_INLINE_MAX];
static uint8_t g_phase4_result_wire[REGISTRY_V1_RESULT_WIRE_MAX];

typedef struct phase4_worker_context {
	process_t *broker;
	size_t result_range_size;
} phase4_worker_context_t;

static int phase4_worker_endpoint_send(void *opaque, uint64_t handle,
		const void *bytes, uint32_t size) {
	phase4_worker_context_t *context = opaque;
	kobject_t *object = NULL;
	int ret = capability_lookup(&context->broker->capabilities, handle,
		KOBJECT_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_SEND, &object);
	if(ret != 0) return ret == -EPIPE ? REGISTRY_V1_WORKER_CLOSED
		: REGISTRY_V1_WORKER_FAILED;
	endpoint_t *endpoint = endpoint_from_kobject(object);
	ret = endpoint_send(endpoint, context->broker->resource_account,
		PROCESS_RESOURCE_QUEUED_MESSAGE, &(endpoint_message_header_t) {
			.opcode = REGISTRY_V1_WATCH_EVENT,
		}, bytes, size);
	endpoint_put(endpoint);
	return ret == 0 ? REGISTRY_V1_WORKER_OK
		: ret == -EAGAIN ? REGISTRY_V1_WORKER_AGAIN
		: ret == -EPIPE ? REGISTRY_V1_WORKER_CLOSED
		: REGISTRY_V1_WORKER_FAILED;
}

static int phase4_worker_target(void *opaque, uint64_t install_handle,
		process_t **out_target) {
	phase4_worker_context_t *context = opaque;
	return process_capability_lookup(context->broker, install_handle,
		CAP_RIGHT_PROCESS_INSTALL_CAPABILITY, out_target);
}

static int phase4_worker_derive(void *opaque, uint64_t source_handle,
		uint64_t install_handle, uint64_t rights, uint32_t flags,
		uint64_t *out_handle) {
	phase4_worker_context_t *context = opaque;
	process_t *target = NULL;
	int ret = phase4_worker_target(opaque, install_handle, &target);
	if(ret == 0) ret = capability_derive(&context->broker->capabilities,
		source_handle, &target->capabilities, rights, flags, out_handle);
	if(target) kobject_put(&target->object);
	return ret;
}

static int phase4_worker_close(void *opaque, uint64_t install_handle,
		uint64_t handle) {
	phase4_worker_context_t *context = opaque;
	if(install_handle == 0)
		return capability_close(&context->broker->capabilities, handle);
	process_t *target = NULL;
	int ret = phase4_worker_target(opaque, install_handle, &target);
	if(ret == 0) ret = capability_close(&target->capabilities, handle);
	if(target) kobject_put(&target->object);
	return ret;
}

static int phase4_worker_result_create(void *opaque, const void *bytes,
		size_t size, uint64_t *out_handle) {
	phase4_worker_context_t *context = opaque;
	if(size == 0 || size > REGISTRY_V1_RESULT_WIRE_MAX) return -E2BIG;
	size_t range_size = (size + MEM_4KMASK) & ~MEM_4KMASK;
	memory_object_t *object = NULL;
	int ret = memory_object_create(range_size, &object);
	if(ret == 0) ret = memory_object_commit(object);
	if(ret == 0) copy_image_to_memory_object(object, bytes, size);
	if(ret == 0) ret = capability_install(&context->broker->capabilities,
		&object->object, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_SEAL
			| CAP_RIGHT_MEMORY_CREATE_SLICE | CAP_RIGHT_DUPLICATE
			| CAP_RIGHT_CLOSE, CAP_ENTRY_DELEGATABLE, out_handle);
	if(ret == 0) context->result_range_size = range_size;
	if(object) kobject_put(&object->object);
	return ret;
}

static int phase4_worker_result_seal(void *opaque, uint64_t handle) {
	phase4_worker_context_t *context = opaque;
	return memory_capability_seal(context->broker, handle, 0,
		context->result_range_size,
		MEMORY_SEAL_NO_WRITE);
}

static int phase4_worker_result_install(void *opaque, uint64_t source_handle,
		uint64_t install_handle, uint64_t *out_handle) {
	phase4_worker_context_t *context = opaque;
	cap_handle_t slice_handle = CAP_HANDLE_INVALID;
	int ret = memory_slice_capability_create(context->broker, source_handle, 0,
		context->result_range_size, MEMORY_PROT_READ,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE,
		CAP_ENTRY_DELEGATABLE, &slice_handle);
	if(ret == 0) ret = phase4_worker_derive(opaque, slice_handle, install_handle,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, out_handle);
	if(slice_handle) (void)capability_close(&context->broker->capabilities,
		slice_handle);
	return ret;
}

static const registry_v1_worker_backend_t g_phase4_worker_backend = {
	.endpoint_send = phase4_worker_endpoint_send,
	.capability_derive = phase4_worker_derive,
	.capability_close = phase4_worker_close,
	.result_slice_create = phase4_worker_result_create,
	.result_slice_seal = phase4_worker_result_seal,
	.result_slice_install = phase4_worker_result_install,
};

static char g_console_probe_buffer[128];
static size_t g_console_probe_length;

static void console_probe_write(const char *data, size_t length) {
	for(size_t i = 0; i < length
			&& g_console_probe_length < sizeof(g_console_probe_buffer); ++i)
		g_console_probe_buffer[g_console_probe_length++] = data[i];
}

static console_t g_console_probe = {
	.name = "integration-probe",
	.write = console_probe_write,
};

static int64_t test_console_lifecycle(void) {
	g_console_probe_length = 0;
	if(console_register(&g_console_probe) != 0) return -EINVAL;
	if(console_register(&g_console_probe) != -EEXIST) return -EINVAL;
	printk("console-lifecycle-probe\n");
	if(g_console_probe_length == 0) return -EIO;
	if(console_unregister(&g_console_probe) != 0) return -EINVAL;
	size_t retired_length = g_console_probe_length;
	printk("console-lifecycle-retired\n");
	if(g_console_probe_length != retired_length) return -EIO;
	if(console_unregister(&g_console_probe) != -ENOENT) return -EINVAL;
	return 0;
}

static int bootstrap_descriptor_validate(
	const bootstrap_descriptor_t *descriptor) {
	if(!descriptor || descriptor->size < sizeof(*descriptor)) return -EINVAL;
	if(descriptor->version != BOOTSTRAP_DESCRIPTOR_VERSION
			|| descriptor->flags != 0)
		return -ENOTSUP;
	if(!user_vaddr_range_allowed(descriptor->entry, 1)) return -EFAULT;
	if(descriptor->stack_base != TEST_STACK_BASE
			|| descriptor->stack_size != TEST_STACK_PAGES * MEM_4K)
		return -EINVAL;
	if(descriptor->stack_pointer != descriptor->stack_base
			+ descriptor->stack_size - TEST_STACK_ALIGNMENT)
		return -EINVAL;
	return 0;
}

static void copy_image_to_memory_object(memory_object_t *object,
	const void *source, size_t size) {
	const uint8_t *source_bytes = source;
	for(size_t offset = 0; offset < size; offset += MEM_4K) {
		size_t chunk = size - offset;
		if(chunk > MEM_4K) chunk = MEM_4K;
		memcpy((void *)vmem_higher_half_from_page(
			object->pages[offset >> MEM_4KSHIFT]), source_bytes + offset, chunk);
	}
}

static thread_t *create_test_process_internal(const void *image,
	size_t image_size, process_t **process_out, bool install_self_caps,
	memory_object_t **code_out) {
	resource_domain_t *root_domain = NULL;
	resource_domain_t *test_domain = NULL;
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t category = 0; category < RESOURCE_CATEGORY_COUNT; category++)
		quotas[category] = 1024 * 1024;
	quotas[RESOURCE_CHILD_DOMAINS] = 64;
	quotas[RESOURCE_PROCESSES] = 64;
	quotas[RESOURCE_THREADS] = 64;
	/* Keep the smoke quota below the independent authority-node limit so its
	 * fill/MOVE probe reaches the resource-domain boundary unambiguously. */
	quotas[RESOURCE_CAP_ENTRIES] = image == &__ring3_smoke
		? 32 : CAP_TABLE_DEFAULT_QUOTA;
	if(resource_domain_create_root(&root_domain) != 0
			|| resource_domain_create_child(root_domain, quotas,
				0x54455354, &test_domain) != 0)
		panic("test: failed to create resource domain");
	process_t *process;
	if(process_create_in_domain(test_domain, 0, &process) != 0)
		panic("test: failed to create process");
	if(image == &__ring3_smoke || image == &__ring3_process_wait
			|| image == &__ring3_phase4_broker) {
		cap_handle_t domain_handle;
		if(capability_install(&process->capabilities, &test_domain->object,
				CAP_RIGHT_RESOURCE_DOMAIN_ALL, CAP_ENTRY_DELEGATABLE,
				&domain_handle) != 0 || domain_handle != cap_handle_make(1, 1))
			panic("test: failed to install smoke resource domain");
	}
	kobject_put(&test_domain->object);
	kobject_put(&root_domain->object);

	memory_object_t *code;
	if(memory_object_create(image_size, &code) != 0
			|| memory_object_commit(code) != 0)
		panic("test: failed to commit code object");
	copy_image_to_memory_object(code, image, image_size);
	if(memory_object_seal_executable(code) != 0
			|| memory_object_map_fixed(&process->address_space, code,
				TEST_CODE_VADDR, MEMORY_PROT_READ | MEMORY_PROT_EXEC) != 0)
		panic("test: failed to map sealed code");
	if(memory_object_protect(code, MEMORY_PROT_READ | MEMORY_PROT_WRITE)
			!= -EPERM)
		panic("test: sealed code regained WRITE");

	memory_object_t *stack = NULL;
	if(memory_object_create(TEST_STACK_PAGES * MEM_4K, &stack) != 0)
		panic("test: failed to create stack object");
	if(!stack || memory_object_commit(stack) != 0
			|| memory_object_map_fixed(&process->address_space, stack,
				TEST_STACK_BASE, 0) != -EINVAL
			|| memory_object_map_fixed(&process->address_space, stack,
				TEST_STACK_BASE, MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: failed to map user stack");
	if(memory_object_protect(stack, MEMORY_PROT_WRITE) != -EINVAL
			|| memory_object_protect(stack, MEMORY_PROT_READ) != 0
			|| memory_object_protect(stack,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: failed to protect user stack");

	if(install_self_caps) {
		cap_handle_t code_handle;
		cap_handle_t stack_handle;
		uint32_t first_slot = image == &__ring3_smoke ? 2 : 1;
		if(capability_install(&process->capabilities, &code->object,
				CAP_RIGHT_MEMORY_MAP, 0, &code_handle) != 0
				|| code_handle != cap_handle_make(first_slot, 1)
				|| capability_install(&process->capabilities, &stack->object,
					CAP_RIGHT_MEMORY_PROTECT, 0, &stack_handle) != 0
					|| stack_handle != cap_handle_make(first_slot + 1, 1))
			panic("test: failed to install deterministic self memory caps");
	}

	memory_object_t *unmap_probe = NULL;
	if(memory_object_create(MEM_4K, &unmap_probe) != 0)
		panic("test: failed to create probe object");
	if(!unmap_probe || memory_object_commit(unmap_probe) != 0
			|| memory_object_map_fixed(&process->address_space, unmap_probe,
				TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0
			|| memory_object_unmap(unmap_probe) != 0
			|| address_space_translate(&process->address_space,
				TEST_REMAP_PROBE_VADDR, &(uintptr_t){0}) != -ENOENT
			|| memory_object_map_fixed(&process->address_space, unmap_probe,
				TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0
			|| memory_object_unmap(unmap_probe) != 0
			|| memory_object_destroy(unmap_probe) != 0)
		panic("test: memory object unmap/remap probe failed");

	/* mapping/capability 持有各自的 reference，bootstrap 不再转移隐式 owner。 */
	if(code_out) *code_out = code;
	else kobject_put(&code->object);
	kobject_put(&stack->object);

	bootstrap_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = BOOTSTRAP_DESCRIPTOR_VERSION,
		.entry = TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - TEST_STACK_ALIGNMENT,
		.stack_base = TEST_STACK_BASE,
		.stack_size = TEST_STACK_PAGES * MEM_4K,
	};
	if(bootstrap_descriptor_validate(&descriptor) != 0)
		panic("test: invalid bootstrap descriptor");

	thread_start_context_t start_context = {
		.instruction_pointer = descriptor.entry,
		.stack_pointer = descriptor.stack_pointer,
		.stack_base = descriptor.stack_base,
		.stack_size = descriptor.stack_size,
	};
	thread_t *thread;
	if(thread_create(process, &start_context, &thread) != 0)
		panic("test: failed to create initial thread");
	*process_out = process;
	return thread;
}

static thread_t *create_test_process(const void *image, size_t image_size,
	process_t **process_out) {
	return create_test_process_internal(image, image_size, process_out, false,
		NULL);
}

static thread_t *create_additional_test_thread(process_t *process,
	uintptr_t stack_base) {
	memory_object_t *stack;
	if(memory_object_create(TEST_STACK_PAGES * MEM_4K, &stack) != 0
			|| memory_object_commit(stack) != 0
			|| memory_object_map_fixed(&process->address_space, stack,
				stack_base, MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: failed to map additional thread stack");
	kobject_put(&stack->object);
	thread_start_context_t context = {
		.instruction_pointer = TEST_CODE_VADDR,
		.stack_pointer = stack_base + TEST_STACK_PAGES * MEM_4K
			- TEST_STACK_ALIGNMENT,
		.stack_base = stack_base,
		.stack_size = TEST_STACK_PAGES * MEM_4K,
	};
	thread_t *thread;
	if(thread_create(process, &context, &thread) != 0)
		panic("test: failed to create additional thread");
	return thread;
}

static int64_t wait_for_process_dead(process_t *process) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(clocksource_ns() < deadline) {
		sched_reap(TEST_REAPER_BUDGET);
		if(process_state_load(process) == PROCESS_DEAD)
			return process->exit_status;
		asm volatile("hlt");
	}
	printk("test: process timeout state=%u as=%u threads=%u live=%u\n",
		process_state_load(process),
		address_space_state_load(&process->address_space),
		atomic_load(&process->thread_count, ATOMIC_ACQUIRE),
		atomic_load(&process->live_thread_count, ATOMIC_ACQUIRE));
	printk("test: replay iter=%u index=%u test=%s order=%x seed=%u "
		"inject=%x inject_seq=%lu\n",
		atomic_load(&g_current_iteration, ATOMIC_ACQUIRE),
		atomic_load(&g_current_test_index, ATOMIC_ACQUIRE),
		g_current_test_name ? g_current_test_name : "none",
		atomic_load(&g_current_order_hash, ATOMIC_ACQUIRE),
		(uint32_t)QEMU_TEST_SEED, (uint32_t)QEMU_TEST_INJECT_MASK,
		atomic_load(&g_inject_sequence, ATOMIC_ACQUIRE));
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		printk("test: cpu=%u as_state=%u active_as=%p pgd=%lx "
			"current=%p next=%p exception=%u sched_stage=%u switch=%lu "
			"tlb={busy=%u request=%lu ack=%lu} lock_depth=%u\n",
			cpu->apic_id,
			atomic_load(&cpu->address_space_state, ATOMIC_ACQUIRE),
			atomic_load(&cpu->active_address_space, ATOMIC_ACQUIRE),
			atomic_load(&cpu->active_pgd_paddr, ATOMIC_ACQUIRE),
			cpu->current_thread, cpu->sched_next_thread,
			atomic_load(&cpu->exception_active, ATOMIC_ACQUIRE),
			atomic_load(&cpu->sched_transition_stage, ATOMIC_ACQUIRE),
			atomic_load(&cpu->switch_generation, ATOMIC_ACQUIRE),
			atomic_load(&cpu->tlb_request_busy, ATOMIC_ACQUIRE),
			atomic_load(&cpu->tlb_request_generation, ATOMIC_ACQUIRE),
			atomic_load(&cpu->tlb_ack_generation, ATOMIC_ACQUIRE),
			atomic_load(&cpu->lockdep_depth, ATOMIC_ACQUIRE));
		thread_t *current = cpu->current_thread;
		if(current)
			printk("test: cpu=%u thread_state=%u owner=%u process=%p "
				"process_state=%u saved_rip=%p saved_rsp=%p\n",
				cpu->apic_id, current->state, current->running_cpu,
				current->process, process_state_load(current->process),
				current->saved_context
					? (void *)current->saved_context->rip : NULL,
				current->saved_context
					? (void *)current->saved_context->rsp : NULL);
	}
	return -EAGAIN;
}

static bool test_drain_deferred_reclaim(uint64_t baseline) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(buddy_allocated_pages() != baseline && clocksource_ns() < deadline) {
		/* Remote switch commit may be the final owner of an exited stack. */
		sched_reschedule_all();
		sched_reap(TEST_REAPER_BUDGET);
		asm volatile("hlt");
	}
	return buddy_allocated_pages() == baseline;
}

static int64_t do_test_ring3(const void *image, size_t image_size,
	int64_t expected_exit) {
	process_t *process;
	thread_t *thread = create_test_process(image, image_size, &process);
	if(thread_start(thread) != 0) panic("test: thread_start failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	if(status != expected_exit)
		printk("test: ring3 exit status=%ld expected=%ld reason=%u flags=%x\n",
			status, expected_exit, process->exit_record.reason,
			process->exit_record.flags);
	kobject_put(&process->object);
	if(status == -EAGAIN) return -EAGAIN;
	return status == expected_exit ? 0 : -EINVAL;
}

static int64_t test_smoke(void) {
	return do_test_ring3(&__ring3_smoke, incbin_sizeof(ring3_smoke), 0);
}

static int64_t test_thread_v2_tls(void) {
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_thread_v2_tls,
		incbin_sizeof(ring3_thread_v2_tls), &process);
	thread->saved_context->regs.rdi = 0x1122334455667788ULL;
	thread->saved_context->regs.rsi = 0x8877665544332211ULL;
	thread->user_fs_base = TEST_STACK_BASE;
	uintptr_t stack_phys;
	if(address_space_translate(&process->address_space, TEST_STACK_BASE,
			&stack_phys) != 0)
		panic("test: thread V2 TLS stack translation failed");
	*(uint64_t *)vmem_higher_half(stack_phys) = 0xa5a55a5adeadbeefULL;
	if(thread_start(thread) != 0) panic("test: thread V2 TLS start failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	if(status == 0 && (process->exit_record.reason
			!= SYSCALL_PROCESS_EXIT_REASON_NORMAL
			|| process->exit_record.status != 0))
		status = -EINVAL;
	kobject_put(&process->object);
	return status == 0 ? 0 : -EINVAL;
}
static int64_t test_copy_to_user(void) {
	return do_test_ring3(ring3_copy_to_user_image,
		(uintptr_t)&__end_ring3_copy_to_user
			- (uintptr_t)ring3_copy_to_user_image, 0);
}
static int64_t test_phase3_nonblocking(void) {
	return do_test_ring3(&__ring3_phase3_nonblocking,
		incbin_sizeof(ring3_phase3_nonblocking), 0);
}

static int64_t test_process_wait(void) {
	return do_test_ring3(&__ring3_process_wait,
		incbin_sizeof(ring3_process_wait), 0);
}

enum {
	FORMAL_WAIT_CALLBACK_NONE,
	FORMAL_WAIT_CALLBACK_SOURCE,
	FORMAL_WAIT_CALLBACK_DEPENDENCY,
};

static int64_t test_process_wait_callback_termination(bool dependency) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *target;
	if(process_create(&target) != 0)
		panic("test: formal wait target create failed");
	process_t *caller;
	thread_t *thread = create_test_process(&__ring3_process_wait_block,
		incbin_sizeof(ring3_process_wait_block), &caller);
	cap_handle_t handle;
	uint64_t rights = CAP_RIGHT_PROCESS_WAIT | CAP_RIGHT_CLOSE;
	uint32_t flags = 0;
	if(dependency) {
		rights |= CAP_RIGHT_REVOKE;
		flags |= CAP_ENTRY_REVOCABLE;
	}
	if(capability_install(&caller->capabilities, &target->object, rights, flags,
			&handle) != 0)
		panic("test: formal wait capability install failed");
	thread->saved_context->regs.rdi = handle;
	atomic_store(&g_formal_wait_callback_thread, thread, ATOMIC_RELEASE);
	atomic_store(&g_formal_wait_callback_kind, dependency
		? FORMAL_WAIT_CALLBACK_DEPENDENCY : FORMAL_WAIT_CALLBACK_SOURCE,
		ATOMIC_RELEASE);
	atomic_store(&g_formal_wait_callback_fired, 0, ATOMIC_RELAXED);
	if(thread_start(thread) != 0)
		panic("test: formal wait caller start failed");
	wait_until_thread_blocked(thread);

	if(dependency) {
		if(capability_revoke(&caller->capabilities, handle) != 0)
			panic("test: formal wait capability revoke failed");
	} else if(!process_begin_exit(target, 17)
			|| process_finalize_if_quiescent(target) != 0) {
		panic("test: formal wait target finalization failed");
	}
	if(atomic_load(&g_formal_wait_callback_fired, ATOMIC_ACQUIRE) != 1)
		panic("test: formal wait callback termination hook did not fire");
	qemu_test_phase4_fault_hit(dependency ? PHASE4_FAULT_WAIT_REVOKE
		: PHASE4_FAULT_WAIT_TARGET_DEATH);
	atomic_store(&g_formal_wait_callback_kind, FORMAL_WAIT_CALLBACK_NONE,
		ATOMIC_RELEASE);
	atomic_store(&g_formal_wait_callback_thread, NULL, ATOMIC_RELEASE);

	int64_t status = wait_for_process_dead(caller);
	if(dependency && (!process_begin_exit(target, 0)
			|| process_finalize_if_quiescent(target) != 0))
		panic("test: revoked formal wait target cleanup failed");
	kobject_put(&thread->object);
	kobject_put(&caller->object);
	kobject_put(&target->object);
	if(status != 0) return -EINVAL;
	return test_drain_deferred_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_process_wait_dead_terminate(void) {
	return test_process_wait_callback_termination(false);
}

static int64_t test_process_wait_revoke_terminate(void) {
	return test_process_wait_callback_termination(true);
}

static registry_v1_key_t phase4_registry_key(uint8_t suffix) {
	registry_v1_key_t key = {
		.name_length = 7,
		.name = "svc/p00",
	};
	key.name[5] = (char)('0' + suffix / 10);
	key.name[6] = (char)('0' + suffix % 10);
	key.interface_id[0] = 0x5a;
	key.interface_id[15] = suffix + 1;
	return key;
}

static void phase4_registry_properties(
		registry_v1_property_t properties[REGISTRY_V1_PROPERTY_MAX]) {
	memset(properties, 0,
		REGISTRY_V1_PROPERTY_MAX * sizeof(*properties));
	for(uint8_t i = 0; i < REGISTRY_V1_PROPERTY_MAX; i++) {
		properties[i].key_length = 2;
		properties[i].key[0] = 'p';
		properties[i].key[1] = (uint8_t)('0' + i);
		properties[i].value_length = REGISTRY_V1_PROPERTY_VALUE_MAX;
		memset(properties[i].value, 'a' + i, sizeof(properties[i].value));
	}
}

static void phase4_wait_control(process_t *broker, volatile uint64_t *control,
		size_t word, uint64_t value) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(control[word] != value && clocksource_ns() < deadline) {
		sched_reap(TEST_REAPER_BUDGET);
		if(process_state_load(broker) == PROCESS_DEAD)
			panic("test: phase4 broker exited before control word=%zu status=%ld "
				"reason=%u", word, broker->exit_record.status,
				broker->exit_record.reason);
		asm volatile("hlt");
	}
	if(control[word] != value)
		panic("test: phase4 broker control timeout word=%zu value=%lu got=%lu",
			word, value, control[word]);
}

static void phase4_wait_client_control(process_t *client,
		volatile uint64_t *control, size_t word, uint64_t value) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(control[word] != value && clocksource_ns() < deadline) {
		asm volatile("hlt");
	}
	if(control[word] != value)
		panic("test: phase4 client control timeout word=%zu state=%u status=%ld",
			word, process_state_load(client), client->exit_record.status);
}

static endpoint_t *phase4_lookup_endpoint(process_t *broker,
		cap_handle_t handle) {
	kobject_t *object = NULL;
	if(capability_lookup_inspect(&broker->capabilities, handle,
			KOBJECT_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_INSPECT, &object) != 0)
		panic("test: phase4 endpoint lookup failed handle=%lx", handle);
	return endpoint_from_kobject(object);
}

static int64_t test_phase4_registry_spawn(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *broker;
	thread_t *broker_thread = create_test_process(&__ring3_phase4_broker,
		incbin_sizeof(ring3_phase4_broker), &broker);
	volatile uint64_t *control;
	memory_object_t *control_object = test_map_control_page(broker, &control);
	if(thread_start(broker_thread) != 0)
		panic("test: phase4 broker start failed");
	phase4_wait_control(broker, control, 0, 1);
	if(control[15] != 0)
		panic("test: phase4 pre-start rollback payload ran");

	registry_v1_t *registry = &g_phase4_registry;
	registry_v1_init(registry, 0x44);
	process_t *provider = NULL;
	process_t *client = NULL;
	if(process_capability_lookup(broker, control[1],
			CAP_RIGHT_PROCESS_INSTALL_CAPABILITY, &provider) != 0
			|| process_capability_lookup(broker, control[2],
				CAP_RIGHT_PROCESS_INSTALL_CAPABILITY, &client) != 0)
		panic("test: phase4 enrollment process lookup failed");
	uint64_t provider_identity = provider->address_space.identity;
	uint64_t client_identity = client->address_space.identity;
	if(memory_object_map_fixed(&client->address_space, control_object,
			TEST_REMAP_PROBE_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: phase4 client control map failed");
	kobject_put(&provider->object);
	if(registry_v1_enroll(registry, provider_identity, control[1], 0x501,
			1, true) != REGISTRY_V1_OK
			|| registry_v1_enroll(registry, client_identity, control[2], 0x502,
				2, false) != REGISTRY_V1_OK)
		panic("test: phase4 enrollment failed");

	registry_v1_key_t key = phase4_registry_key(0);
	uint64_t generation;
	endpoint_t *wire_endpoint = phase4_lookup_endpoint(broker, control[21]);
	endpoint_message_header_t wire_header;
	uint32_t wire_size;
	if(endpoint_receive(wire_endpoint, g_phase4_wire_message,
			sizeof(g_phase4_wire_message), &wire_header, &wire_size) != 0
			|| wire_size != sizeof(registry_v1_message_header_t))
		panic("test: phase4 registry wire endpoint receive failed");
	memset(&g_phase4_publish_descriptor, 0,
		sizeof(g_phase4_publish_descriptor));
	registry_v1_publish_descriptor_t *publish_descriptor =
		&g_phase4_publish_descriptor.descriptor;
	publish_descriptor->header.size =
		sizeof(g_phase4_publish_descriptor);
	publish_descriptor->header.version = 1;
	publish_descriptor->name_length = key.name_length;
	publish_descriptor->property_count = REGISTRY_V1_PROPERTY_MAX;
	publish_descriptor->major = 1;
	memcpy(publish_descriptor->interface_id, key.interface_id, 16);
	memcpy(publish_descriptor->name, key.name, key.name_length);
	publish_descriptor->listener_queue_depth = 4;
	publish_descriptor->maximum_inline_bytes = 64;
	publish_descriptor->maximum_queued_inline_bytes = 256;
	publish_descriptor->provider_nonce = 0x111;
	publish_descriptor->properties_offset = sizeof(*publish_descriptor);
	registry_v1_property_t phase4_properties[REGISTRY_V1_PROPERTY_MAX];
	phase4_registry_properties(phase4_properties);
	for(uint8_t i = 0; i < REGISTRY_V1_PROPERTY_MAX; i++) {
		registry_v1_property_record_t *property =
			&g_phase4_publish_descriptor.properties[i];
		property->key_length = phase4_properties[i].key_length;
		property->value_length = phase4_properties[i].value_length;
		memcpy(property->key, phase4_properties[i].key,
			phase4_properties[i].key_length);
		memcpy(property->value, phase4_properties[i].value,
			phase4_properties[i].value_length);
	}
	registry_v1_dispatch_completion_t wire_completion = {
		.listener_handle = control[3],
		.lease_handle = control[17],
	};
	if(registry_v1_dispatch(registry, provider_identity,
			g_phase4_wire_message, wire_size, publish_descriptor,
			sizeof(g_phase4_publish_descriptor), &wire_completion,
			&g_phase4_dispatch_output) != REGISTRY_V1_OK
			|| g_phase4_dispatch_output.inline_size != 72
			|| g_phase4_dispatch_output.opcode != REGISTRY_V1_PUBLISH_REPLY
			|| memcmp(g_phase4_dispatch_output.inline_bytes + 16,
				g_phase4_wire_message + 16, 8) != 0)
		panic("test: phase4 registry wire publish dispatch failed");
	memcpy(&generation, g_phase4_dispatch_output.inline_bytes + 40,
		sizeof(generation));
	if(generation != 1)
		panic("test: phase4 wire publish generation failed");
	endpoint_put(wire_endpoint);
	registry_v1_connect_tx_t connect;
	if(registry_v1_connect_prepare(registry, client_identity, &key, 1, 0, 1,
			&connect) != REGISTRY_V1_OK || connect.listener != control[3])
		panic("test: phase4 connect prepare failed");
	connect.actual_rights = CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_CLOSE;
	connect.actual_flags = 0;
	phase4_worker_context_t worker = { .broker = broker };
	uint64_t client_handle;
	if(registry_v1_worker_connect(registry, &connect,
			&g_phase4_worker_backend, &worker, &client_handle, &generation)
			!= REGISTRY_V1_OK || client_handle == 0 || generation != 1)
		panic("test: phase4 connect commit failed");
	control[4] = client_handle;
	thread_t *client_thread = NULL;
	if(thread_capability_lookup_inspect(broker, control[16],
			CAP_RIGHT_THREAD_START, &client_thread) != 0)
		panic("test: phase4 client thread lookup failed");
	client_thread->saved_context->regs.rsi = client_handle;
	kobject_put(&client_thread->object);

	endpoint_limits_t watch_limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = REGISTRY_V1_INLINE_MAX,
		.maximum_queued_inline_bytes = REGISTRY_V1_INLINE_MAX,
	};
	endpoint_t *watch_endpoint = NULL;
	if(endpoint_create(broker->resource_account, PROCESS_RESOURCE_ENDPOINT_FIXED,
			PROCESS_RESOURCE_QUEUED_MESSAGE, &watch_limits, &watch_endpoint) != 0
			|| endpoint_bind_owner(watch_endpoint, client) != 0)
		panic("test: phase4 watch endpoint create failed");
	cap_handle_t watch_source = CAP_HANDLE_INVALID;
	if(capability_install(&broker->capabilities, endpoint_kobject(watch_endpoint),
			CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_RECEIVE
				| CAP_RIGHT_ENDPOINT_INSPECT
				| CAP_RIGHT_ENDPOINT_SHUTDOWN | CAP_RIGHT_DUPLICATE
				| CAP_RIGHT_CLOSE, CAP_ENTRY_DELEGATABLE, &watch_source) != 0)
		panic("test: phase4 watch source install failed");
	uint64_t watch_client_handle = 0;
	if(phase4_worker_derive(&worker, watch_source, control[2],
			CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_ENDPOINT_SHUTDOWN
				| CAP_RIGHT_CLOSE, 0, &watch_client_handle) != 0)
		panic("test: phase4 watch client install failed");
	registry_v1_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	if(registry_v1_watch_create(registry, client_identity, &filter, false,
			watch_source, true, &watch) != REGISTRY_V1_OK)
		panic("test: phase4 watch create failed");
	uint32_t watch_sent;
	if(registry_v1_worker_drain_watch(registry, watch,
			&g_phase4_worker_backend, &worker, 1, &watch_sent)
			!= REGISTRY_V1_WORKER_OK || watch_sent != 1)
		panic("test: phase4 watch ADDED send failed");
	endpoint_inspect_t watch_inspect;
	if(endpoint_inspect(watch_endpoint, &watch_inspect) != 0
			|| watch_inspect.queue_count != 1)
		panic("test: phase4 watch ADDED not queued count=%u waiters=%u",
			watch_inspect.queue_count, watch_inspect.receive_waiter_count);
	control[23] = watch_client_handle;
	control[22] = 1;

	for(uint8_t i = 1; i < REGISTRY_V1_MAX_PUBLICATIONS; i++) {
		registry_v1_key_t extra = phase4_registry_key(i);
		registry_v1_publish_tx_t extra_tx;
		if(registry_v1_publish_prepare_properties(registry, provider_identity,
				&extra, 1, 0, phase4_properties, REGISTRY_V1_PROPERTY_MAX,
				i + 1, 0, &extra_tx) != REGISTRY_V1_OK
				|| registry_v1_publish_commit(registry, &extra_tx, 0x700 + i,
					0x800 + i, NULL) != REGISTRY_V1_OK)
			panic("test: phase4 watch fill failed index=%u", i);
	}
	registry_v1_key_t removed1 = phase4_registry_key(1);
	registry_v1_key_t removed2 = phase4_registry_key(2);
	if(registry_v1_unpublish(registry, provider_identity, &removed1, 1, 3)
			!= REGISTRY_V1_OK
			|| registry_v1_unpublish(registry, provider_identity, &removed2, 1, 3)
				!= REGISTRY_V1_OK)
		panic("test: phase4 watch overflow setup failed");

	endpoint_t *old_listener = phase4_lookup_endpoint(broker, control[3]);
	endpoint_t *old_lease = phase4_lookup_endpoint(broker, control[17]);
	control[8] = 1;
	phase4_wait_client_control(client, control, 24, 1);
	if(registry_v1_worker_drain_watch(registry, watch,
			&g_phase4_worker_backend, &worker, REGISTRY_V1_WATCH_QUEUE_DEPTH,
			&watch_sent) != REGISTRY_V1_WORKER_AGAIN || watch_sent != 1)
		panic("test: phase4 watch backpressure missing");
	control[25] = 1;
	phase4_wait_client_control(client, control, 35, 1);
	if(registry_v1_worker_drain_watch(registry, watch,
			&g_phase4_worker_backend, &worker, 1, &watch_sent)
			!= REGISTRY_V1_WORKER_OK || watch_sent != 1)
		panic("test: phase4 watch OVERFLOW send failed");
	control[36] = 1;
	phase4_wait_client_control(client, control, 26, 1);

	registry_v1_worker_rescan_result_t rescan_result;
	if(registry_v1_worker_rescan(registry, clocksource_ns(), client_identity,
			watch, 0, registry->epoch, &g_phase4_worker_backend, &worker,
			g_phase4_result_wire, &rescan_result) != REGISTRY_V1_OK
			|| rescan_result.record_count != REGISTRY_V1_RESCAN_PAGE
			|| rescan_result.wire_size != REGISTRY_V1_RESULT_WIRE_MAX
			|| rescan_result.next_cursor == 0 || rescan_result.client_handle == 0)
		panic("test: phase4 worker rescan first page failed");
	control[27] = rescan_result.client_handle;
	control[28] = rescan_result.record_count;
	control[29] = 1;
	phase4_wait_client_control(client, control, 30, 1);
	if(registry_v1_worker_rescan(registry, clocksource_ns(), client_identity,
			watch, rescan_result.next_cursor, registry->epoch,
			&g_phase4_worker_backend, &worker, g_phase4_result_wire,
			&rescan_result) != REGISTRY_V1_OK
			|| rescan_result.record_count != REGISTRY_V1_MAX_PUBLICATIONS
				- REGISTRY_V1_RESCAN_PAGE - 2
			|| rescan_result.next_cursor != 0 || rescan_result.client_handle == 0)
		panic("test: phase4 worker rescan second page failed");
	for(size_t i = 0; i < REGISTRY_V1_MAX_CURSORS; i++)
		if(registry->cursors[i].occupied)
			panic("test: phase4 committed cursor was not cleaned up");
	control[31] = rescan_result.client_handle;
	control[32] = rescan_result.record_count;
	control[33] = 1;
	phase4_wait_client_control(client, control, 34, 1);
	kobject_put(&client->object);
	phase4_wait_control(broker, control, 9, 1);
	endpoint_inspect_t old_inspect;
	if(endpoint_inspect(old_listener, &old_inspect) != 0
			|| !(old_inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 provider death did not close old listener");
	endpoint_inspect_t old_lease_inspect;
	if(endpoint_inspect(old_lease, &old_lease_inspect) != 0
			|| !(old_lease_inspect.state_flags
				& ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 provider death did not close old lease");
	registry_v1_provider_dead(registry, provider_identity, 2);
	if(registry_v1_connect_prepare(registry, client_identity, &key, 1, 0, 0,
			&connect) != REGISTRY_V1_NOT_FOUND)
		panic("test: phase4 dead provider remained connectable");

	phase4_wait_control(broker, control, 12, 1);
	process_t *restart = NULL;
	if(process_capability_lookup(broker, control[10],
			CAP_RIGHT_PROCESS_INSTALL_CAPABILITY, &restart) != 0)
		panic("test: phase4 restart process lookup failed");
	uint64_t restart_identity = restart->address_space.identity;
	kobject_put(&restart->object);
	registry_v1_publish_tx_t publish;
	if(registry_v1_enroll(registry, restart_identity, control[10], 0x503,
			1, true) != REGISTRY_V1_OK
			|| registry_v1_publish_prepare(registry, restart_identity, &key, 1, 1,
				0x222, 1, &publish) != REGISTRY_V1_OK
			|| registry_v1_publish_commit(registry, &publish, control[11],
				control[19], &generation) != REGISTRY_V1_OK
			|| generation != 2 || control[11] == control[3])
		panic("test: phase4 restart generation/listener failed");
	endpoint_inspect_t still_old;
	if(endpoint_inspect(old_listener, &still_old) != 0
			|| !(still_old.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 old session redirected on restart");
	endpoint_t *new_listener = phase4_lookup_endpoint(broker, control[11]);
	endpoint_t *new_lease = phase4_lookup_endpoint(broker, control[19]);
	endpoint_inspect_t new_inspect;
	if(endpoint_inspect(new_listener, &new_inspect) != 0
			|| (new_inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 new listener not live before restart commit");
	endpoint_inspect_t new_lease_inspect;
	if(endpoint_inspect(new_lease, &new_lease_inspect) != 0
			|| (new_lease_inspect.state_flags
				& ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 new lease not live before restart commit");

	supervisor_v1_t supervisor;
	supervisor_v1_init(&supervisor, 2, TIME_1MS, 4 * TIME_1MS);
	uint64_t restart_at;
	if(!supervisor_v1_record_failure(&supervisor, clocksource_ns(), &restart_at)
			|| restart_at == 0)
		panic("test: phase4 supervisor backoff failed");
	supervisor_v1_record_stable(&supervisor);
	control[13] = 1;
	phase4_wait_control(broker, control, 14, 1);
	if(endpoint_inspect(new_listener, &new_inspect) != 0
			|| !(new_inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 restart owner death did not close listener");
	if(endpoint_inspect(new_lease, &new_lease_inspect) != 0
			|| !(new_lease_inspect.state_flags
				& ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 restart owner death did not close lease");

	endpoint_put(old_listener);
	endpoint_put(old_lease);
	endpoint_put(new_listener);
	endpoint_put(new_lease);
	endpoint_put(watch_endpoint);
	(void)capability_close(&broker->capabilities, watch_source);
	kobject_put(&broker_thread->object);
	int64_t status = wait_for_process_dead(broker);
	kobject_put(&broker->object);
	kobject_put(&control_object->object);
	if(status != 0) return -EINVAL;
	return test_drain_deferred_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_futex_abi(void) {
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_futex_abi,
		incbin_sizeof(ring3_futex_abi), &process);
	if(thread_start(thread) != 0) panic("test: futex ABI start failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);
	if(status != 0) printk("test: futex ABI ring3 status=%ld\n", status);
	return status == 0 ? 0 : -EINVAL;
}

static int64_t test_futex_fifo_count(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *threads[3];
	threads[0] = create_test_process(&__ring3_futex_wait,
		incbin_sizeof(ring3_futex_wait), &process);
	threads[1] = create_additional_test_thread(process,
		TEST_STACK_BASE - TEST_STACK_PAGES * MEM_4K);
	threads[2] = create_additional_test_thread(process,
		TEST_STACK_BASE - 2 * TEST_STACK_PAGES * MEM_4K);
	memory_object_t *shared;
	if(memory_object_create(MEM_4K, &shared) != 0
			|| memory_object_commit(shared) != 0
			|| memory_object_map_fixed(&process->address_space, shared,
				TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: futex shared page setup failed");
	volatile uint32_t *words = (void *)vmem_higher_half_from_page(shared->pages[0]);
	words[0] = 1;
	words[4] = UINT32_MAX;
	words[5] = UINT32_MAX;
	words[6] = UINT32_MAX;
	for(uint32_t i = 0; i < 3; i++) {
		if(thread_start(threads[i]) != 0)
			panic("test: futex waiter start failed");
		uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
		while(process->address_space.futex_waiter_count != i + 1
				&& clocksource_ns() < deadline)
			asm volatile("pause");
		if(process->address_space.futex_waiter_count != i + 1)
			panic("test: futex waiter did not publish");
	}
	if(futex_wake_syscall(process, TEST_REMAP_PROBE_VADDR, 2, 0) != 2)
		panic("test: futex wake count failed");
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(words[8 / 4] != 2 && clocksource_ns() < deadline)
		asm volatile("pause");
	if(words[8 / 4] != 2 || words[4] != 0 || words[5] != 0
			|| words[6] != UINT32_MAX)
		panic("test: futex FIFO selection failed done=%u status=%x/%x/%x",
			words[8 / 4], words[4], words[5], words[6]);
	if(futex_wake_syscall(process, TEST_REMAP_PROBE_VADDR, 1, 0) != 1)
		panic("test: futex final wake failed");
	for(uint32_t i = 0; i < 3; i++) kobject_put(&threads[i]->object);
	if(wait_for_process_dead(process) != 0)
		panic("test: futex waiter process failed");
	kobject_put(&process->object);
	kobject_put(&shared->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static memory_object_t *test_map_control_page(process_t *process,
		volatile uint64_t **out_words) {
	memory_object_t *object;
	if(memory_object_create(MEM_4K, &object) != 0
			|| memory_object_commit(object) != 0
			|| memory_object_map_fixed(&process->address_space, object,
				TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: control page setup failed");
	*out_words = (void *)vmem_higher_half_from_page(object->pages[0]);
	memset((void *)*out_words, 0, MEM_4K);
	return object;
}

static void test_wait_for_futex_count(process_t *process, uint32_t count) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(process->address_space.futex_waiter_count != count
			&& clocksource_ns() < deadline)
		asm volatile("hlt");
	if(process->address_space.futex_waiter_count != count)
		panic("test: futex waiter count=%u expected=%u",
			process->address_space.futex_waiter_count, count);
}

static int64_t test_futex_unmap_remap(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_futex_remap,
		incbin_sizeof(ring3_futex_remap), &process);
	volatile uint64_t *words;
	memory_object_t *old = test_map_control_page(process, &words);
	memory_object_t *result;
	if(memory_object_create(MEM_4K, &result) != 0
			|| memory_object_commit(result) != 0
			|| memory_object_map_fixed(&process->address_space, result,
				TEST_REMAP_RESULT_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: futex remap result page setup failed");
	volatile uint64_t *result_words = (void *)vmem_higher_half_from_page(
		result->pages[0]);
	memset((void *)result_words, 0, MEM_4K);
	*(volatile uint32_t *)words = 1;
	if(thread_start(thread) != 0) panic("test: futex unmap start failed");
	test_wait_for_futex_count(process, 1);
	if(memory_object_unmap_in(old, &process->address_space) != 0)
		panic("test: futex explicit unmap failed");
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(result_words[1] == 0 && clocksource_ns() < deadline)
		asm volatile("hlt");
	if(result_words[1] != 1 || (int64_t)result_words[0] != -EFAULT
			|| process_state_load(process) != PROCESS_ACTIVE
			|| process->address_space.futex_waiter_count != 0)
		panic("test: futex unmap result not synchronized result=%ld published=%lu "
			"process=%u waiters=%u", (int64_t)result_words[0], result_words[1],
			process_state_load(process),
			process->address_space.futex_waiter_count);

	memory_object_t *replacement;
	int create_ret = memory_object_create(MEM_4K, &replacement);
	int commit_ret = create_ret == 0 ? memory_object_commit(replacement) : 0;
	int map_ret = create_ret == 0 && commit_ret == 0
		? memory_object_map_fixed(&process->address_space, replacement,
			TEST_REMAP_PROBE_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) : 0;
	if(create_ret != 0 || commit_ret != 0 || map_ret != 0) {
		uintptr_t translated;
		int translate_ret = paging_translate(process->address_space.pgd,
			TEST_REMAP_PROBE_VADDR, &translated);
		panic("test: futex same-VA remap failed create=%d commit=%d map=%d "
			"process=%u as=%u refs=%u gate=%x waiters=%u pte=%d/%lx "
			"mappings_empty=%u",
			create_ret, commit_ret, map_ret, process_state_load(process),
			address_space_state_load(&process->address_space),
			atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE),
			atomic_load(&process->address_space.user_return_gate,
				ATOMIC_ACQUIRE),
			process->address_space.futex_waiter_count, translate_ret,
			translate_ret == 0 ? translated : 0,
			list_empty(&process->address_space.mappings));
	}
	*(volatile uint32_t *)vmem_higher_half_from_page(replacement->pages[0]) = 1;
	if(process->address_space.futex_waiter_count != 0
			|| futex_wake_syscall(process, TEST_REMAP_PROBE_VADDR, 1, 0) != 0)
		panic("test: old futex waiter survived same-VA remap");
	result_words[2] = 1;
	int64_t status = wait_for_process_dead(process);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	kobject_put(&old->object);
	kobject_put(&result->object);
	kobject_put(&replacement->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return status == -EFAULT && buddy_allocated_pages() == baseline ? 0 : -EINVAL;
}

static int64_t test_futex_address_space_isolation(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *processes[2];
	thread_t *threads[2];
	memory_object_t *objects[2];
	for(uint32_t i = 0; i < 2; i++) {
		threads[i] = create_test_process(&__ring3_futex_result,
			incbin_sizeof(ring3_futex_result), &processes[i]);
		volatile uint64_t *words;
		objects[i] = test_map_control_page(processes[i], &words);
		*(volatile uint32_t *)words = 1;
		if(thread_start(threads[i]) != 0)
			panic("test: isolated futex start failed");
		test_wait_for_futex_count(processes[i], 1);
	}
	if(futex_wake_syscall(processes[0], TEST_REMAP_PROBE_VADDR, 1, 0) != 1
			|| processes[1]->address_space.futex_waiter_count != 1)
		panic("test: private futex crossed address spaces");
	if(futex_wake_syscall(processes[1], TEST_REMAP_PROBE_VADDR, 1, 0) != 1)
		panic("test: isolated futex second wake failed");
	for(uint32_t i = 0; i < 2; i++) {
		if(wait_for_process_dead(processes[i]) != 0)
			panic("test: isolated futex waiter failed");
		kobject_put(&threads[i]->object);
		kobject_put(&processes[i]->object);
		kobject_put(&objects[i]->object);
	}
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_futex_death_cleanup(void) {
	uint64_t baseline = buddy_allocated_pages();
	for(uint32_t process_death = 0; process_death < 2; process_death++) {
		process_t *process;
		thread_t *thread = create_test_process(&__ring3_futex_result,
			incbin_sizeof(ring3_futex_result), &process);
		volatile uint64_t *words;
		memory_object_t *object = test_map_control_page(process, &words);
		*(volatile uint32_t *)words = 1;
		if(thread_start(thread) != 0) panic("test: futex death start failed");
		test_wait_for_futex_count(process, 1);
		if(process_death) {
			if(!process_begin_exit(process, 77))
				panic("test: futex process death begin failed");
			sched_terminate_process_threads(process);
		} else if(thread_terminate(thread) != 0) {
			panic("test: futex thread death failed");
		}
		kobject_put(&thread->object);
		uint64_t deadline = clocksource_ns() + 6 * TEST_WATCHDOG_TIMEOUT;
		while((process->address_space.futex_waiter_count != 0
				|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 0)
				&& clocksource_ns() < deadline) {
			sched_reschedule_all();
			sched_reap(CAP_TABLE_DEFAULT_QUOTA);
			asm volatile("hlt");
		}
		if(process->address_space.futex_waiter_count != 0
				|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 0
				|| process_state_load(process) != PROCESS_DEAD
				|| (process_death ? process->exit_status != 77
					: process->exit_status != 0))
			panic("test: futex death cleanup failed state=%u threads=%u status=%ld",
				process_state_load(process),
				atomic_load(&process->thread_count, ATOMIC_ACQUIRE),
				process->exit_status);
		kobject_put(&process->object);
		kobject_put(&object->object);
	}
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

typedef enum {
	ENDPOINT_BLOCK_RECEIVE_WAKE,
	ENDPOINT_BLOCK_SEND_WAKE,
	ENDPOINT_BLOCK_EXPIRED,
	ENDPOINT_BLOCK_FUTURE,
	ENDPOINT_BLOCK_CANCEL,
	ENDPOINT_BLOCK_SHUTDOWN,
	ENDPOINT_BLOCK_OWNER_DEATH,
	ENDPOINT_BLOCK_RECEIVE_RETRY,
} endpoint_block_case_t;

static void test_wait_for_endpoint_waiter(endpoint_t *endpoint,
		bool sender) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	endpoint_inspect_t inspect;
	do {
		if(endpoint_inspect(endpoint, &inspect) != 0)
			panic("test: endpoint waiter inspect failed");
		if(sender ? inspect.send_waiter_count == 1
				: inspect.receive_waiter_count == 1)
			return;
		asm volatile("hlt");
	} while(clocksource_ns() < deadline);
	panic("test: endpoint waiter did not publish send=%u receive=%u",
		inspect.send_waiter_count, inspect.receive_waiter_count);
}

static int64_t run_endpoint_block_case(endpoint_block_case_t test_case) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_endpoint_wait,
		incbin_sizeof(ring3_endpoint_wait), &process);
	volatile uint64_t *control;
	memory_object_t *control_object = test_map_control_page(process, &control);
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 8,
		.maximum_queued_inline_bytes = 8,
	};
	endpoint_t *endpoint;
	if(endpoint_create(process->resource_account, PROCESS_RESOURCE_ENDPOINT_FIXED,
			PROCESS_RESOURCE_QUEUED_MESSAGE, &limits, &endpoint) != 0
			|| endpoint_bind_owner(endpoint, process) != 0)
		panic("test: blocking endpoint setup failed");
	cap_handle_t endpoint_handle;
	if(capability_install(&process->capabilities, endpoint_kobject(endpoint),
			CAP_RIGHT_ENDPOINT_ALL, 0, &endpoint_handle) != 0)
		panic("test: blocking endpoint install failed");
	control[0] = endpoint_handle;
	control[1] = UINT64_MAX;
	control[2] = 0;
	control[3] = test_case == ENDPOINT_BLOCK_SEND_WAKE ? 2
		: test_case == ENDPOINT_BLOCK_RECEIVE_RETRY ? 3 : 1;

	wait_token_object_t *token = NULL;
	if(test_case == ENDPOINT_BLOCK_EXPIRED) control[1] = 0;
	if(test_case == ENDPOINT_BLOCK_FUTURE)
		control[1] = clocksource_ns() + TIME_1MS;
	if(test_case == ENDPOINT_BLOCK_CANCEL) {
		cap_handle_t token_handle;
		if(wait_token_object_create(&token) != 0
				|| capability_install(&process->capabilities, &token->object,
					CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
					0, &token_handle) != 0)
			panic("test: blocking endpoint token setup failed");
		control[2] = token_handle;
	}

	endpoint_message_header_t header = {
		.transaction_tag = 0x1234,
		.user_cookie = 0x5678,
		.opcode = 9,
	};
	if(test_case == ENDPOINT_BLOCK_SEND_WAKE
			|| test_case == ENDPOINT_BLOCK_RECEIVE_RETRY) {
		if(endpoint_send(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &header, "wake", 4) != 0)
			panic("test: blocking endpoint prefill failed");
	}
	if(thread_start(thread) != 0) panic("test: blocking endpoint start failed");

	if(test_case == ENDPOINT_BLOCK_RECEIVE_WAKE) {
		test_wait_for_endpoint_waiter(endpoint, false);
		if(endpoint_send(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &header, "wake", 4) != 0)
			panic("test: blocking receive wake failed");
	} else if(test_case == ENDPOINT_BLOCK_SEND_WAKE) {
		test_wait_for_endpoint_waiter(endpoint, true);
		char payload[8];
		uint32_t length;
		if(endpoint_receive(endpoint, payload, sizeof(payload), &header,
				&length) != 0 || length != 4)
			panic("test: blocking send wake failed");
	} else if(test_case == ENDPOINT_BLOCK_CANCEL) {
		test_wait_for_endpoint_waiter(endpoint, false);
		if(wait_token_object_cancel(token) != 0)
			panic("test: blocking endpoint cancel failed");
	} else if(test_case == ENDPOINT_BLOCK_SHUTDOWN) {
		test_wait_for_endpoint_waiter(endpoint, false);
		if(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_SEND) != 0)
			panic("test: blocking endpoint shutdown failed");
	} else if(test_case == ENDPOINT_BLOCK_OWNER_DEATH) {
		test_wait_for_endpoint_waiter(endpoint, false);
		if(endpoint_owner_dead(endpoint) != 0)
			panic("test: blocking endpoint owner death failed");
	}

	int64_t status = wait_for_process_dead(process);
	int64_t expected = test_case == ENDPOINT_BLOCK_EXPIRED
		|| test_case == ENDPOINT_BLOCK_FUTURE ? -ETIMEDOUT
		: test_case == ENDPOINT_BLOCK_CANCEL ? -ECANCELED
		: test_case == ENDPOINT_BLOCK_SHUTDOWN
			|| test_case == ENDPOINT_BLOCK_OWNER_DEATH ? -EPIPE : 0;
	endpoint_inspect_t inspect;
	if(endpoint_inspect(endpoint, &inspect) != 0
			|| inspect.send_waiter_count != 0 || inspect.receive_waiter_count != 0)
		panic("test: blocking endpoint waiter leak");
	if(token) wait_token_object_put(token);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	kobject_put(&control_object->object);
	endpoint_put(endpoint);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return status == expected && buddy_allocated_pages() == baseline ? 0 : -EINVAL;
}

static int64_t test_endpoint_blocking(void) {
	for(endpoint_block_case_t test_case = ENDPOINT_BLOCK_RECEIVE_WAKE;
			test_case <= ENDPOINT_BLOCK_RECEIVE_RETRY; test_case++)
		if(run_endpoint_block_case(test_case) != 0) return -EINVAL;
	return 0;
}

static int64_t test_endpoint_owner_last_thread_exit(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *owner;
	thread_t *owner_thread = create_test_process(&__ring3_thread_exit,
		incbin_sizeof(ring3_thread_exit), &owner);
	process_t *waiter;
	thread_t *waiter_thread = create_test_process(&__ring3_endpoint_wait,
		incbin_sizeof(ring3_endpoint_wait), &waiter);
	volatile uint64_t *control;
	memory_object_t *control_object = test_map_control_page(waiter, &control);
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 8,
		.maximum_queued_inline_bytes = 8,
	};
	endpoint_t *endpoint;
	if(endpoint_create(owner->resource_account,
			PROCESS_RESOURCE_ENDPOINT_FIXED, PROCESS_RESOURCE_QUEUED_MESSAGE,
			&limits, &endpoint) != 0
			|| endpoint_bind_owner(endpoint, owner) != 0)
		panic("test: endpoint last-thread owner setup failed");
	cap_handle_t endpoint_handle;
	if(capability_install(&waiter->capabilities, endpoint_kobject(endpoint),
			CAP_RIGHT_ENDPOINT_RECEIVE, 0, &endpoint_handle) != 0)
		panic("test: endpoint last-thread waiter install failed");
	control[0] = endpoint_handle;
	control[1] = UINT64_MAX;
	control[2] = 0;
	control[3] = 1;

	if(thread_start(waiter_thread) != 0)
		panic("test: endpoint last-thread waiter start failed");
	test_wait_for_endpoint_waiter(endpoint, false);
	if(thread_start(owner_thread) != 0)
		panic("test: endpoint last-thread owner start failed");

	int64_t owner_status = wait_for_process_dead(owner);
	int64_t waiter_status = wait_for_process_dead(waiter);
	endpoint_inspect_t inspect;
	if(endpoint_inspect(endpoint, &inspect) != 0
			|| inspect.send_waiter_count != 0
			|| inspect.receive_waiter_count != 0
			|| !(inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: endpoint last-thread waiter leak or owner shutdown missing");

	kobject_put(&owner_thread->object);
	kobject_put(&waiter_thread->object);
	kobject_put(&owner->object);
	kobject_put(&waiter->object);
	kobject_put(&control_object->object);
	endpoint_put(endpoint);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return owner_status == 0 && waiter_status == -EPIPE
		&& buddy_allocated_pages() == baseline ? 0 : -EINVAL;
}

static int64_t test_kernel_half_fault(void) {
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_fault,
		incbin_sizeof(ring3_fault), &process);
	if(thread_start(thread) != 0) panic("test: fault thread start failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	bool valid = status == -INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.reason == SYSCALL_PROCESS_EXIT_REASON_USER_FAULT
		&& process->exit_record.fault_vector == INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.fault_address == 0xffff800000000000ULL
		&& process->exit_record.fault_instruction_pointer != 0;
	kobject_put(&process->object);
	return valid ? 0 : -EINVAL;
}
static int64_t test_sealed_write(void) {
	return do_test_ring3(&__ring3_write_code, incbin_sizeof(ring3_write_code),
		-INTERRUPT_VECTOR_PAGE_FAULT);
}
static int64_t test_nx_stack_exec(void) {
	return do_test_ring3(&__ring3_exec_stack, incbin_sizeof(ring3_exec_stack),
		-INTERRUPT_VECTOR_PAGE_FAULT);
}
static int64_t do_test_ring3_self_caps(const void *image, size_t image_size) {
	process_t *process;
	thread_t *thread = create_test_process_internal(
		image, image_size, &process, true, NULL);
	if(thread_start(thread) != 0) panic("test: self-cap thread_start failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);
	if(status == -EAGAIN) return -EAGAIN;
	return status == -EFAULT ? 0 : -EINVAL;
}
static int64_t test_self_unmap_code_return(void) {
	return do_test_ring3_self_caps(&__ring3_self_unmap_code,
		incbin_sizeof(ring3_self_unmap_code));
}
static int64_t test_self_protect_stack_return(void) {
	return do_test_ring3_self_caps(&__ring3_self_protect_stack,
		incbin_sizeof(ring3_self_protect_stack));
}
static int64_t test_ud(void) {
	return do_test_ring3(&__ring3_ud, incbin_sizeof(ring3_ud),
		-INTERRUPT_VECTOR_INVALID_OPCODE);
}
static int64_t test_gp(void) {
	return do_test_ring3(&__ring3_gp, incbin_sizeof(ring3_gp),
		-INTERRUPT_VECTOR_GENERAL_PROTECTION);
}

static int64_t test_multithread(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *first = create_test_process(&__ring3_thread_exit,
		incbin_sizeof(ring3_thread_exit), &process);
	thread_t *second = create_additional_test_thread(process,
		TEST_STACK_BASE - TEST_STACK_PAGES * MEM_4K);

	thread_suspend_token_t token_a, token_b;
	if(thread_suspend(first, &token_a) != 0
			|| thread_suspend(first, &token_b) != 0
			|| thread_start(first) != 0
			|| first->state != THREAD_SUSPENDED
			|| thread_start(second) != 0
			|| thread_resume(first, token_a) != 0
			|| first->state != THREAD_SUSPENDED
			|| thread_resume(first, token_a) != -ESTALE
			|| thread_resume(first, token_b) != 0)
		panic("test: multithread suspend probe failed");
	kobject_put(&first->object);
	kobject_put(&second->object);

	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);

	if(status == -EAGAIN) return -EAGAIN;
	if(status != 0) return -EINVAL;
	if(!test_drain_deferred_reclaim(baseline)) return -ENOMEM;
	return 0;
}

static int64_t test_remote_stop(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process);

	if(thread_start(thread) != 0)
		panic("test: remote_stop thread_start failed");
	kobject_put(&thread->object);

	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(thread) != THREAD_RUNNING
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(thread_state_load(thread) != THREAD_RUNNING)
		panic("test: remote_stop thread never ran");

	thread_suspend_token_t token;
	if(thread_suspend(thread, &token) != 0
			|| thread_state_load(thread) != THREAD_SUSPENDED
			|| thread->running_cpu != THREAD_CPU_NONE
			|| thread_resume(thread, token) != 0
			|| thread_terminate(thread) != 0)
		panic("test: remote_stop suspend/resume/terminate failed");

	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);

	if(status == -EAGAIN) return -EAGAIN;
	if(status != 0) return -EINVAL;
	if(!test_drain_deferred_reclaim(baseline)) return -ENOMEM;
	return 0;
}

static int64_t test_thread_reap_while_address_space_resident(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *resident = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process);
	thread_t *exiting = create_additional_test_thread(process,
		TEST_STACK_BASE - TEST_STACK_PAGES * MEM_4K);

	if(thread_start(exiting) != 0)
		panic("test: exiting thread_start failed");
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(exiting) != THREAD_RUNNING
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(thread_state_load(exiting) != THREAD_RUNNING
			|| thread_terminate(exiting) != 0)
		panic("test: exiting thread terminate failed");
	if(thread_start(resident) != 0)
		panic("test: resident thread_start failed");
	deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(resident) != THREAD_RUNNING
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(thread_state_load(resident) != THREAD_RUNNING)
		panic("test: resident thread did not run");

	deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(exiting) != THREAD_DEAD
			&& clocksource_ns() < deadline) {
		sched_reap(TEST_REAPER_BUDGET);
		asm volatile("hlt");
	}
	if(thread_state_load(exiting) != THREAD_DEAD)
		panic("test: exited thread remained bound to address-space residency");
	if(thread_state_load(resident) != THREAD_RUNNING)
		panic("test: address-space resident thread stopped before reap");

	kobject_put(&exiting->object);
	if(thread_terminate(resident) != 0)
		panic("test: resident thread terminate failed");
	kobject_put(&resident->object);
	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);
	if(status == -EAGAIN) return status;
	if(status != 0) return -EINVAL;
	return test_drain_deferred_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_remote_tlb_shootdown(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	memory_object_t *code = NULL;
	thread_t *thread = create_test_process_internal(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process, false, &code);
	if(thread_start(thread) != 0)
		panic("test: remote TLB thread_start failed");
	kobject_put(&thread->object);

	uint64_t completed_before = paging_test_remote_shootdowns();
	paging_flush_tlb((pgd_t *)vmem_higher_half(g_kernel_pgd_paddr),
		vmem_higher_half(g_kernel_pgd_paddr));
	if(paging_test_remote_shootdowns() <= completed_before)
		panic("test: kernel TLB probe completed without remote ACK");

	if(memory_object_protect(code, MEMORY_PROT_READ) != 0)
		panic("test: remote TLB protect failed");

	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);
	kobject_put(&code->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	if(status == -EAGAIN) return status;
	if(status != -INTERRUPT_VECTOR_PAGE_FAULT) return -EINVAL;
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_cooperative_tlb_service(void) {
	uint64_t before = paging_test_cooperative_services();
	paging_test_service_local_request();
	return paging_test_cooperative_services() == before + 1 ? 0 : -EIO;
}

static int64_t test_capability_probe(void) {
	capability_table_t source;
	capability_table_t target;
	capability_table_t lineage;
	capability_table_init(&source, 2);
	capability_table_init(&target, 1);
	capability_table_init(&lineage, 3);

	memory_object_t *object;
	if(memory_object_create(MEM_4K, &object) != 0)
		panic("test: capability probe object create failed");

	const uint64_t full_rights = CAP_RIGHT_MEMORY_MAP
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE
		| CAP_RIGHT_REVOKE;
	const uint32_t full_flags = CAP_ENTRY_TRANSFERABLE
		| CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE;
	cap_handle_t original;
	if(capability_install(&source, &object->object, full_rights,
			full_flags, &original) != 0)
		panic("test: capability install failed");

	cap_handle_t duplicate;
	if(capability_duplicate(&source, original,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, &duplicate) != 0)
		panic("test: capability duplicate failed");
	cap_handle_t rejected = CAP_HANDLE_INVALID;
	if(capability_duplicate(&source, original,
			full_rights | CAP_RIGHT_MEMORY_SEAL, full_flags, &rejected) != -EPERM
			|| rejected != CAP_HANDLE_INVALID)
		panic("test: duplicate widened rights");
	if(capability_duplicate(&source, original, CAP_RIGHT_MEMORY_MAP,
			0, &rejected) != -EDQUOT || rejected != CAP_HANDLE_INVALID)
		panic("test: capability quota not enforced");

	kobject_t *lookup = NULL;
	if(capability_lookup(&source, duplicate, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_TRANSFER, &lookup) != -EPERM || lookup)
		panic("test: attenuated capability retained transfer right");

	memory_object_t *blocker;
	if(memory_object_create(MEM_4K, &blocker) != 0)
		panic("test: target quota blocker create failed");
	cap_handle_t blocker_handle;
	if(capability_install(&target, &blocker->object, CAP_RIGHT_CLOSE, 0,
			&blocker_handle) != 0)
		panic("test: target quota fill failed");

	cap_handle_t moved = CAP_HANDLE_INVALID;
	if(capability_move(&source, original, &target, full_rights,
			full_flags, &moved) != -EDQUOT || moved != CAP_HANDLE_INVALID)
		panic("test: failed move not atomic");
	if(capability_lookup(&source, original, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_TRANSFER, &lookup) != 0)
		panic("test: failed move consumed source authority");
	kobject_put(lookup);

	if(capability_close(&target, blocker_handle) != 0
			|| capability_move(&source, original, &target, full_rights,
				full_flags, &moved) != 0)
		panic("test: capability move failed");
	if(capability_lookup(&source, original, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_MEMORY_MAP, &lookup) != -EBADF || lookup)
		panic("test: moved source handle remained valid");
	if(capability_lookup(&target, moved, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_MEMORY_MAP, &lookup) != 0)
		panic("test: moved target handle invalid");
	kobject_put(lookup);

	cap_handle_t gated_source;
	if(capability_install(&source, &blocker->object, full_rights,
			full_flags, &gated_source) != 0)
		panic("test: failed to prepare capability gate source");
	capability_table_stop_accepting(&target);
	cap_handle_t gated_result = CAP_HANDLE_INVALID;
	if(capability_install(&target, &blocker->object, CAP_RIGHT_CLOSE, 0,
			&gated_result) != -EPIPE || gated_result != CAP_HANDLE_INVALID
			|| capability_derive(&source, gated_source, &target,
				full_rights, full_flags, &gated_result) != -EPIPE
			|| gated_result != CAP_HANDLE_INVALID
			|| capability_move(&source, gated_source, &target,
				full_rights, full_flags, &gated_result) != -EPIPE
			|| gated_result != CAP_HANDLE_INVALID)
		panic("test: stopped capability table accepted an install");
	if(capability_lookup(&source, gated_source, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_TRANSFER, &lookup) != 0)
		panic("test: rejected move consumed source capability");
	kobject_put(lookup);
	if(capability_close(&source, gated_source) != 0)
		panic("test: failed to release capability gate source");

	uint32_t stale_slot = cap_handle_slot(duplicate);
	uint32_t stale_generation = cap_handle_generation(duplicate);
	if(capability_close(&source, duplicate) != 0)
		panic("test: close duplicate failed");
	source.allocation_hint = stale_slot;
	cap_handle_t reused;
	if(capability_install(&source, &blocker->object, CAP_RIGHT_CLOSE, 0,
			&reused) != 0
			|| cap_handle_slot(reused) != stale_slot
			|| cap_handle_generation(reused) == stale_generation)
		panic("test: slot reuse did not advance generation");
	if(capability_lookup(&source, duplicate, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_CLOSE, &lookup) != -ESTALE || lookup)
		panic("test: stale handle reached reused slot");
	if(capability_close(&source, reused) != 0)
		panic("test: release reused slot failed");

	cap_handle_t lineage_root;
	if(capability_install(&lineage, &object->object, full_rights,
			full_flags, &lineage_root) != 0)
		panic("test: install lineage root failed");
	cap_handle_t child;
	if(capability_derive(&lineage, lineage_root, &source,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE
				| CAP_RIGHT_REVOKE,
			CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, &child) != 0)
		panic("test: derive cross-table child failed");
	cap_handle_t grandchild;
	if(capability_duplicate(&source, child,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, &grandchild) != 0)
		panic("test: derive grandchild failed");
	/* 销毁 parent table 只 detach entry，不撤销已派生的 child authority。 */
	capability_table_destroy(&lineage);
	if(capability_install(&lineage, &object->object,
			CAP_RIGHT_CLOSE, 0, &reused) != -EPIPE
			|| capability_lookup(&lineage, lineage_root,
				KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_CLOSE, &lookup) != -EBADF
			|| lookup
			|| capability_lookup(&source, grandchild,
				KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup) != 0)
		panic("test: destroy parent table violated detach contract");
	kobject_put(lookup);
	lookup = NULL;
	if(capability_revoke(&source, child) != 0)
		panic("test: subtree revoke failed");
	if(capability_lookup(&source, child, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_MEMORY_MAP, &lookup) != -EBADF || lookup
			|| capability_lookup(&source, grandchild,
				KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP,
				&lookup) != -EBADF || lookup)
		panic("test: subtree revoke left descendant authority");

	capability_table_t closing_table;
	capability_table_init(&closing_table, 1);
	memory_object_t *closing_object;
	if(memory_object_create(MEM_4K, &closing_object) != 0)
		panic("test: closing gate object create failed");
	cap_handle_t closing_handle;
	if(capability_install(&closing_table, &closing_object->object,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER
				| CAP_RIGHT_CLOSE,
			CAP_ENTRY_TRANSFERABLE, &closing_handle) != 0
			|| kobject_begin_close(&closing_object->object) != 0
			|| kobject_begin_close(&closing_object->object) != -EPIPE)
		panic("test: closing gate publication failed");
	cap_handle_t closing_result = CAP_HANDLE_INVALID;
	capability_table_t closing_target;
	capability_table_init(&closing_target, 1);
	if(capability_install(&closing_target, &closing_object->object,
			CAP_RIGHT_CLOSE, 0, &closing_result) != -EPIPE
			|| closing_result != CAP_HANDLE_INVALID
			|| capability_duplicate(&closing_table, closing_handle,
				CAP_RIGHT_MEMORY_MAP, 0, &closing_result) != -EPIPE
			|| closing_result != CAP_HANDLE_INVALID
			|| capability_move(&closing_table, closing_handle, &closing_target,
				CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0,
				&closing_result) != -EPIPE
			|| closing_result != CAP_HANDLE_INVALID)
		panic("test: closing object published new capability authority");
	if(capability_lookup(&closing_table, closing_handle,
			KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup) != -EPIPE
			|| lookup)
		panic("test: ordinary lookup crossed closing gate");
	if(capability_lookup_inspect(&closing_table, closing_handle,
			KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup) != 0
			|| !lookup)
		panic("test: inspect lookup rejected retained closing object");
	/* destroy 与已返回的 operation reference 解耦，后者保持 object 存活。 */
	capability_table_destroy(&closing_target);
	capability_table_destroy(&closing_table);
	kobject_t *destroyed_lookup = NULL;
	if(capability_lookup_inspect(&closing_table, closing_handle,
			KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &destroyed_lookup)
			!= -EBADF || destroyed_lookup)
		panic("test: destroyed table retained an entry");
	kobject_put(lookup);
	lookup = NULL;
	kobject_put(&closing_object->object);

	capability_table_destroy(&source);
	capability_table_destroy(&target);
	capability_table_destroy(&lineage);
	kobject_put(&object->object);
	kobject_put(&blocker->object);
	return 0;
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
			|| memory_capability_map(process, handle, TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: mapped-cap-exit probe prepare failed");

	if(!process_begin_exit(process, 0))
		panic("test: mapped-cap-exit begin failed");
	/* 覆盖 queued process 被另一条路径同步 finalize 后的 reaper drain。 */
	process_retire(process);
	if(process_finalize_if_quiescent(process) != 0
			|| process_state_load(process) != PROCESS_DEAD)
		panic("test: mapped capability prevented finalization");
	process_reap(CAP_TABLE_DEFAULT_QUOTA);

	kobject_put(&process->object);
	return 0;
}

static int64_t test_remote_map_operation_gate(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *source;
	process_t *target;
	if(process_create(&source) != 0 || process_create(&target) != 0)
		panic("test: remote map process create failed");

	cap_handle_t handle;
	uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
		| CAP_RIGHT_CLOSE;
	if(memory_capability_create(source, MEM_4K, rights, 0, &handle) != 0
			|| memory_capability_map_process(source, handle, target,
				TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0
			|| atomic_load(&target->address_space.active_refs,
				ATOMIC_ACQUIRE) != 0)
		panic("test: remote map did not balance address-space operation");
	cap_handle_t retained;
	if(capability_duplicate(&source->capabilities, handle,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, &retained) != 0
			|| capability_close(&source->capabilities, handle) != 0)
		panic("test: remote map authority close prepare failed");
	/* V1 mapping 是 target address-space effect，不随 source entry close 追溯撤销。 */
	irq_flags_t target_irq_flags = ranked_spinlock_acquire(
		&target->address_space.page_table_lock);
	int mapping_ret = paging_translate(target->address_space.pgd,
		TEST_REMAP_PROBE_VADDR, &(uintptr_t){0});
	ranked_spinlock_release(&target->address_space.page_table_lock,
		target_irq_flags);
	if(mapping_ret != 0)
		panic("test: source close revoked committed remote mapping");

	if(!process_begin_exit(target, 0)
			|| memory_capability_map_process(source, retained, target,
				TEST_REMAP_PROBE_VADDR + MEM_4K,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != -EPERM
			|| atomic_load(&target->address_space.active_refs,
				ATOMIC_ACQUIRE) != 0
			|| process_finalize_if_quiescent(target) != 0)
		panic("test: remote map operation gate accepted draining target");

	if(capability_close(&source->capabilities, retained) != 0
			|| !process_begin_exit(source, 0)
			|| process_finalize_if_quiescent(source) != 0)
		panic("test: remote map cleanup failed");
	kobject_put(&target->object);
	kobject_put(&source->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_memory_protect_rollback(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	memory_object_t *object;
	if(process_create(&process) != 0
			|| memory_object_create(2 * MEM_4K, &object) != 0
			|| memory_object_commit(object) != 0
			|| memory_object_map_fixed(&process->address_space, object,
				TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: protect rollback prepare failed");

	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&process->address_space.page_table_lock);
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	if(paging_unmap_unlocked(process->address_space.pgd,
			TEST_REMAP_PROBE_VADDR + MEM_4K, &reclaim) != 0) {
		ranked_spinlock_release(&process->address_space.page_table_lock,
			irq_flags);
		panic("test: protect rollback fault injection failed");
	}
	ranked_spinlock_release(&process->address_space.page_table_lock, irq_flags);
	paging_flush_tlb(process->address_space.pgd,
		TEST_REMAP_PROBE_VADDR + MEM_4K);
	paging_reclaim_batch_release(&reclaim);

	if(memory_object_protect_in(object, &process->address_space,
			MEMORY_PROT_READ) != -ENOENT
			|| !address_space_user_access_ok(&process->address_space,
				TEST_REMAP_PROBE_VADDR, USER_ACCESS_WRITE))
		panic("test: protect rollback did not restore prior permissions");

	irq_flags = ranked_spinlock_acquire(
		&process->address_space.page_table_lock);
	int ret = paging_map_noreplace_unlocked(process->address_space.pgd,
		TEST_REMAP_PROBE_VADDR + MEM_4K,
		pmem_paddr_from_page(object->pages[1]), PAGE_RW | PAGE_US | PAGE_NX);
	ranked_spinlock_release(&process->address_space.page_table_lock, irq_flags);
	if(ret != 0) panic("test: protect rollback mapping repair failed");
	paging_flush_tlb(process->address_space.pgd,
		TEST_REMAP_PROBE_VADDR + MEM_4K);

	if(memory_object_unmap_in(object, &process->address_space) != 0
			|| memory_object_destroy(object) != 0
			|| !process_begin_exit(process, 0)
			|| process_finalize_if_quiescent(process) != 0)
		panic("test: protect rollback cleanup failed");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_memory_object_operation_gate(void) {
	uint64_t baseline = buddy_allocated_pages();
	memory_object_t *object;
	if(memory_object_create(MEM_4K, &object) != 0)
		panic("test: memory operation gate create failed");

	/* 确定性模拟已经在线性化到 destroy 之前、尚未结束的公开操作。 */
	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	object->active_operations++;
	ranked_spinlock_release(&object->lock, irq_flags);
	if(memory_object_destroy(object) != -EBUSY
			|| atomic_load(&object->object.lifecycle, ATOMIC_ACQUIRE)
				!= KOBJECT_LIVE)
		panic("test: destroy crossed active memory operation");
	irq_flags = ranked_spinlock_acquire(&object->lock);
	object->active_operations--;
	ranked_spinlock_release(&object->lock, irq_flags);
	if(memory_object_commit(object) != 0 || memory_object_destroy(object) != 0)
		panic("test: memory object did not close after operation drain");
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);

	if(memory_object_create(MEM_4K, &object) != 0
			|| kobject_begin_close(&object->object) != 0
			|| memory_object_commit(object) != -EPIPE
			|| memory_object_seal_range(object, 0, MEM_4K,
				MEMORY_SEAL_NO_WRITE) != -EPIPE)
		panic("test: closing memory object accepted a new operation");
	kobject_put(&object->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_inert_process_terminate(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process);
	cap_handle_t process_handle;
	cap_handle_t thread_handle;
	if(capability_install(&process->capabilities, &process->object,
			CAP_RIGHT_PROCESS_INSPECT | CAP_RIGHT_CLOSE, 0,
			&process_handle) != 0
			|| capability_install(&process->capabilities, &thread->object,
				CAP_RIGHT_THREAD_INSPECT | CAP_RIGHT_CLOSE, 0,
				&thread_handle) != 0)
		panic("test: lifecycle gate capability setup failed");

	if(!process_begin_exit(process, 0))
		panic("test: inert process terminate did not begin exit");
	kobject_t *lookup = NULL;
	if(capability_lookup(&process->capabilities, process_handle,
			KOBJECT_TYPE_PROCESS, CAP_RIGHT_PROCESS_INSPECT, &lookup) != -EPIPE
			|| lookup
			|| capability_lookup_inspect(&process->capabilities, process_handle,
				KOBJECT_TYPE_PROCESS, CAP_RIGHT_PROCESS_INSPECT, &lookup) != 0
			|| !lookup)
		panic("test: process closing gate violated");
	kobject_put(lookup);
	lookup = NULL;
	sched_terminate_process_threads(process);
	if(capability_lookup(&process->capabilities, thread_handle,
			KOBJECT_TYPE_THREAD, CAP_RIGHT_THREAD_INSPECT, &lookup) != -EPIPE
			|| lookup
			|| capability_lookup_inspect(&process->capabilities, thread_handle,
				KOBJECT_TYPE_THREAD, CAP_RIGHT_THREAD_INSPECT, &lookup) != 0
			|| !lookup)
		panic("test: thread closing gate violated");
	kobject_put(lookup);
	if(capability_close(&process->capabilities, thread_handle) != 0
			|| capability_close(&process->capabilities, process_handle) != 0)
		panic("test: lifecycle gate capability cleanup failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);

	if(status != 0) return -EINVAL;
	if(buddy_allocated_pages() != baseline) return -ENOMEM;
	return 0;
}

static int64_t test_inert_thread_capability_close(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *initial = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process);

	cap_handle_t process_handle;
	uint64_t process_rights = CAP_RIGHT_PROCESS_CREATE_THREAD | CAP_RIGHT_CLOSE;
	if(capability_install(&process->capabilities, &process->object,
			process_rights, 0, &process_handle) != 0)
		panic("test: failed to install self process capability");

	thread_start_context_t context = {
		.instruction_pointer = TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - TEST_STACK_ALIGNMENT,
		.stack_base = TEST_STACK_BASE,
		.stack_size = TEST_STACK_PAGES * MEM_4K,
	};
	cap_handle_t thread_handle;
	if(thread_capability_create(process, process_handle, &context,
			CAP_RIGHT_THREAD_INSPECT | CAP_RIGHT_CLOSE, 0, &thread_handle) != 0
			|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 2
			|| capability_close(&process->capabilities, thread_handle) != 0)
		panic("test: inert thread capability close prepare failed");

	/*
	 * 不先运行 kobject reaper：确定性覆盖零引用 INERT thread 仍链接在
	 * process->threads 时，另一条路径开始 terminate 的竞态窗口。
	 */
	if(!process_begin_exit(process, 0))
		panic("test: inert close/terminate begin exit failed");
	sched_terminate_process_threads(process);
	if(capability_close(&process->capabilities, process_handle) != 0)
		panic("test: failed to close self process capability");

	/* 初始 thread 已由 terminate path 持有 scheduler reference。 */
	kobject_put(&initial->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	int64_t status = wait_for_process_dead(process);
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	if(status != 0) return -EINVAL;
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_thread_start_revalidates_context(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process);
	if(process_state_load(process) != PROCESS_INERT
			|| process_start(process) != -ENOTSUP
			|| memory_object_unmap_address_space_first(
				&process->address_space) != 0
			|| thread_start(thread) != -EFAULT
			|| process_state_load(process) != PROCESS_INERT)
		panic("test: thread start accepted stale entry mapping");
	if(!process_begin_exit(process, 0) || thread_terminate(thread) != 0)
		panic("test: stale entry cleanup failed");
	kobject_put(&thread->object);
	if(wait_for_process_dead(process) != 0)
		panic("test: stale entry process did not retire");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);

	thread = create_test_process_internal(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process, true, NULL);
	int protect_ret = memory_capability_protect(process, cap_handle_make(2, 1),
		MEMORY_PROT_READ);
	int start_ret = thread_start(thread);
	if(protect_ret != 0 || start_ret != -EFAULT
			|| process_state_load(process) != PROCESS_INERT)
		panic("test: thread start accepted stale stack mapping protect=%d start=%d",
			protect_ret, start_ret);
	if(!process_begin_exit(process, 0) || thread_terminate(thread) != 0)
		panic("test: stale stack cleanup failed");
	kobject_put(&thread->object);
	if(wait_for_process_dead(process) != 0)
		panic("test: stale stack process did not retire");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_thread_capability_install_failure_reap(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *target;
	thread_t *initial = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &target);
	process_t *caller;
	if(process_create(&caller) != 0)
		panic("test: failed-install caller create failed");

	caller->capabilities.quota = 1;
	cap_handle_t process_handle;
	if(capability_install(&caller->capabilities, &target->object,
			CAP_RIGHT_PROCESS_CREATE_THREAD | CAP_RIGHT_CLOSE,
			0, &process_handle) != 0)
		panic("test: failed-install process capability failed");
	thread_start_context_t context = {
		.instruction_pointer = TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - TEST_STACK_ALIGNMENT,
		.stack_base = TEST_STACK_BASE,
		.stack_size = TEST_STACK_PAGES * MEM_4K,
	};
	uint64_t thread_usage_baseline;
	if(resource_account_read(target->resource_account, RESOURCE_THREADS,
			&thread_usage_baseline, NULL) != 0)
		panic("test: failed to read thread usage baseline");
	cap_handle_t rejected = CAP_HANDLE_INVALID;
	if(thread_capability_create(caller, process_handle, &context,
			CAP_RIGHT_THREAD_INSPECT, 0, &rejected) != -EDQUOT
			|| rejected != CAP_HANDLE_INVALID)
		panic("test: thread capability install failure not reported");
	qemu_test_phase4_fault_hit(PHASE4_FAULT_THREAD_CAP_INSTALL);

	/* Failed publication must leave exactly the pre-existing inert thread. */
	sched_reap(TEST_REAPER_BUDGET);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	uint64_t thread_usage;
	if(resource_account_read(target->resource_account, RESOURCE_THREADS,
			&thread_usage, NULL) != 0
			|| thread_usage != thread_usage_baseline
			|| atomic_load(&target->thread_count, ATOMIC_ACQUIRE) != 1)
		panic("test: failed thread publication leaked process membership");
	if(capability_close(&caller->capabilities, process_handle) != 0
			|| !process_begin_exit(caller, 0)
			|| process_finalize_if_quiescent(caller) != 0)
		panic("test: failed-install caller cleanup failed");
	kobject_put(&caller->object);

	if(!process_begin_exit(target, 0) || thread_terminate(initial) != 0)
		panic("test: failed-install target cleanup failed");
	kobject_put(&initial->object);
	if(wait_for_process_dead(target) != 0)
		panic("test: failed-install target did not retire");
	kobject_put(&target->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_thread_create_failure_unwind(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *initial = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process);
	thread_start_context_t context = {
		.instruction_pointer = TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - TEST_STACK_ALIGNMENT,
		.stack_base = TEST_STACK_BASE,
		.stack_size = TEST_STACK_PAGES * MEM_4K,
	};
	uint64_t usage_baseline;
	if(resource_account_read(process->resource_account, RESOURCE_THREADS,
			&usage_baseline, NULL) != 0)
		panic("test: failed to read create unwind baseline");

	thread_t *rejected = NULL;
	qemu_test_thread_create_fault_arm(TEST_THREAD_CREATE_FAULT_KERNEL_STACK);
	if(thread_create(process, &context, &rejected) != -ENOMEM || rejected)
		panic("test: kernel stack failure injection did not fail create");
	uint64_t usage;
	if(resource_account_read(process->resource_account, RESOURCE_THREADS,
			&usage, NULL) != 0 || usage != usage_baseline)
		panic("test: kernel stack failure leaked thread charge");
	sched_reap(TEST_REAPER_BUDGET);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);

	qemu_test_thread_create_fault_arm(TEST_THREAD_CREATE_FAULT_PROCESS_DYING);
	if(thread_create(process, &context, &rejected) != -EPERM || rejected
			|| process_state_load(process) != PROCESS_DYING)
		panic("test: process DYING revalidation injection did not fail create");
	if(resource_account_read(process->resource_account, RESOURCE_THREADS,
			&usage, NULL) != 0 || usage != usage_baseline
			|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 1)
		panic("test: process DYING revalidation leaked thread ownership");
	sched_reap(TEST_REAPER_BUDGET);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);

	if(thread_terminate(initial) != 0)
		panic("test: create unwind process cleanup failed");
	kobject_put(&initial->object);
	if(wait_for_process_dead(process) != -ECANCELED)
		panic("test: create unwind process did not retire");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static uint64_t phase4_resource_usage(resource_account_t *account,
		size_t category) {
	uint64_t usage = UINT64_MAX;
	if(resource_account_read(account, category, &usage, NULL) != 0)
		panic("test: phase4 resource usage read failed category=%zu", category);
	return usage;
}

static int64_t test_phase4_resource_endpoint_faults(void) {
	uint64_t baseline = buddy_allocated_pages();
	resource_domain_t *root = NULL;
	resource_domain_t *domain = NULL;
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = 16;
	quotas[RESOURCE_CHILD_DOMAINS] = 1;
	quotas[RESOURCE_PROCESSES] = 2;
	quotas[RESOURCE_ENDPOINT_FIXED_BYTES] = 4096;
	quotas[RESOURCE_QUEUED_MESSAGE_BYTES] = 4096;
	if(resource_domain_create_root(&root) != 0
			|| resource_domain_create_child(root, quotas, 0, &domain) != 0)
		panic("test: phase4 fault resource setup failed");
	resource_domain_t *held_domain = NULL;
	resource_domain_t *rejected_domain = NULL;
	if(resource_domain_create_child(domain, quotas, 0, &held_domain) != 0)
		panic("test: phase4 child quota fill failed");
	uint64_t child_baseline = phase4_resource_usage(&domain->account,
		RESOURCE_CHILD_DOMAINS);
	if(resource_domain_create_child(domain, quotas, 0, &rejected_domain) != -EDQUOT
			|| rejected_domain
			|| phase4_resource_usage(&domain->account, RESOURCE_CHILD_DOMAINS)
				!= child_baseline)
		panic("test: phase4 child quota rollback failed");
	qemu_test_phase4_fault_hit(PHASE4_FAULT_RESOURCE_CHILD_QUOTA);

	process_t *owner = NULL;
	process_t *installer = NULL;
	process_t *rejected_process = NULL;
	if(process_create_in_domain(domain, 0, &owner) != 0
			|| process_create_in_domain(domain, 0, &installer) != 0)
		panic("test: phase4 fault process setup failed");
	uint64_t process_usage = phase4_resource_usage(&domain->account,
		RESOURCE_PROCESSES);
	if(process_create_in_domain(domain, 0, &rejected_process) != -EDQUOT
			|| rejected_process
			|| phase4_resource_usage(&domain->account, RESOURCE_PROCESSES)
				!= process_usage)
		panic("test: phase4 process quota rollback failed");
	qemu_test_phase4_fault_hit(PHASE4_FAULT_RESOURCE_PROCESS_QUOTA);

	uint64_t fixed_baseline = phase4_resource_usage(&domain->account,
		RESOURCE_ENDPOINT_FIXED_BYTES);
	for(uint32_t point = TEST_ENDPOINT_V2_FAULT_DOMAIN;
			point <= TEST_ENDPOINT_V2_FAULT_CAP_INSTALL; point++) {
		if(endpoint_test_v2_fault_transaction(installer, &domain->account, owner,
				point) != -ENOMEM)
			panic("test: phase4 endpoint V2 rollback failed point=%u", point);
		kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
		if(phase4_resource_usage(&domain->account,
				RESOURCE_ENDPOINT_FIXED_BYTES) != fixed_baseline
				|| !list_empty(&owner->owned_endpoints))
			panic("test: phase4 endpoint V2 rollback leaked point=%u", point);
	}

	if(!process_begin_exit(owner, 0) || process_finalize_if_quiescent(owner) != 0
			|| !process_begin_exit(installer, 0)
			|| process_finalize_if_quiescent(installer) != 0)
		panic("test: phase4 fault process cleanup failed");
	kobject_put(&owner->object);
	kobject_put(&installer->object);
	kobject_put(&held_domain->object);
	kobject_put(&domain->object);
	kobject_put(&root->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_dead_process_inspect_and_operation_gate(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *observer;
	process_t *target;
	if(process_create(&observer) != 0 || process_create(&target) != 0)
		panic("test: inspect process creation failed");

	cap_handle_t handle;
	if(capability_install(&observer->capabilities, &target->object,
			CAP_RIGHT_PROCESS_INSPECT | CAP_RIGHT_CLOSE, 0, &handle) != 0)
		panic("test: inspect capability install failed");
	if(!address_space_try_reserve_operation(&target->address_space)
			|| !process_begin_exit(target, 37)
			|| process_finalize_if_quiescent(target) != -EBUSY)
		panic("test: address-space operation did not block finalization");

	address_space_release_active(&target->address_space);
	process_reap(CAP_TABLE_DEFAULT_QUOTA);
	if(process_state_load(target) != PROCESS_DEAD)
		panic("test: target did not finalize after operation release");

	process_t *inspected = NULL;
	if(process_capability_lookup(observer, handle,
			CAP_RIGHT_PROCESS_INSPECT, &inspected) != -EPIPE || inspected)
		panic("test: live lookup accepted DEAD process");
	if(process_capability_lookup_inspect(observer, handle,
			CAP_RIGHT_PROCESS_INSPECT, &inspected) != 0
			|| process_state_load(inspected) != PROCESS_DEAD
			|| inspected->exit_status != 37)
		panic("test: inspect lookup rejected DEAD process record");
	kobject_put(&inspected->object);

	if(capability_close(&observer->capabilities, handle) != 0)
		panic("test: inspect capability close failed");
	kobject_put(&target->object);
	if(!process_begin_exit(observer, 0)
			|| process_finalize_if_quiescent(observer) != 0)
		panic("test: observer finalization failed");
	kobject_put(&observer->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_address_space_last_release_handoff(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	if(process_create(&process) != 0
			|| !address_space_try_reserve_operation(&process->address_space)
			|| !process_begin_exit(process, 0))
		panic("test: last-release handoff prepare failed");
	process_retire(process);
	kobject_put(&process->object);
	atomic_store(&g_last_release_reap_seen, 0, ATOMIC_RELAXED);
	atomic_store(&g_last_release_reap_armed, 1, ATOMIC_RELEASE);
	address_space_release_active(&process->address_space);
	if(atomic_load(&g_last_release_reap_seen, ATOMIC_ACQUIRE) != 1)
		panic("test: last-release handoff hook was not reached");
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_scheduler_commit_exit(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process);
	atomic_store(&g_commit_exit_seen, 0, ATOMIC_RELAXED);
	atomic_store(&g_commit_exit_process, process, ATOMIC_RELEASE);
	if(thread_start(thread) != 0)
		panic("test: commit-exit thread start failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	atomic_store(&g_commit_exit_process, NULL, ATOMIC_RELEASE);
	if(atomic_load(&g_commit_exit_seen, ATOMIC_ACQUIRE) != 1)
		panic("test: scheduler commit-exit hook was not reached");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	if(status == -EAGAIN) return status;
	return status == -ECANCELED && buddy_allocated_pages() == baseline
		? 0 : -EINVAL;
}

typedef enum {
	WAIT_RACE_WAKE,
	WAIT_RACE_DESTROY,
	WAIT_RACE_TERMINATE,
} wait_race_action_t;

static void wait_hook_configure(wait_hook_action_t action, wq_id_t queue,
	ipcbuf_handle_t value) {
	g_wait_hook_queue = queue;
	g_wait_hook_value = value;
	atomic_store(&g_wait_hook_action, action, ATOMIC_RELEASE);
}

static void wait_until_thread_blocked(thread_t *thread) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(thread) != THREAD_BLOCKED
			&& clocksource_ns() < deadline)
		asm volatile("hlt");
	if(thread_state_load(thread) != THREAD_BLOCKED)
		panic("test: wait hook thread did not block state=%u",
			thread_state_load(thread));

	/* hook 已在 wqueue 内保留 operation ref，关闭全局测试入口。 */
	atomic_store(&g_wait_hook_action, WAIT_HOOK_NONE, ATOMIC_RELEASE);
}

static int64_t run_wqueue_blocked_case(bool writer,
	wait_race_action_t action) {
	wq_id_t queue;
	if(wq_create(1, &queue) != 0)
		panic("test: blocked wqueue create failed");
	if(writer && wq_enqueue(queue, 11, WQ_WAIT_NONBLOCKING) != 0)
		panic("test: blocked writer prefill failed");

	wait_hook_configure(writer ? WAIT_HOOK_WRITER : WAIT_HOOK_READER,
		queue, 22);
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_wait_hook,
		incbin_sizeof(ring3_wait_hook), &process);
	if(thread_start(thread) != 0)
		panic("test: blocked waiter thread_start failed");
	wait_until_thread_blocked(thread);

	bool queue_destroyed = false;
	if(action == WAIT_RACE_WAKE) {
		ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
		if(writer) {
			if(wq_dequeue(queue, WQ_WAIT_NONBLOCKING, &value) != 0
					|| value != 11)
				panic("test: blocked writer wake failed");
		} else if(wq_enqueue(queue, 22, WQ_WAIT_NONBLOCKING) != 0) {
			panic("test: blocked reader wake failed");
		}
	} else if(action == WAIT_RACE_DESTROY) {
		if(wq_destroy(queue) != 0)
			panic("test: blocked waiter destroy failed");
		queue_destroyed = true;
	} else if(thread_terminate(thread) != 0) {
		panic("test: blocked waiter terminate failed");
	}

	int64_t status = wait_for_process_dead(process);
	if(status == -EAGAIN) panic("test: blocked waiter process timeout");
	if(action == WAIT_RACE_DESTROY) {
		if(status != -EPIPE)
			panic("test: destroyed waiter status=%ld", status);
	} else if(status != 0) {
		panic("test: resumed/terminated waiter status=%ld", status);
	}

	if(action == WAIT_RACE_WAKE) {
		ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
		if(writer) {
			if(wq_dequeue(queue, WQ_WAIT_NONBLOCKING, &value) != 0
					|| value != 22)
				panic("test: resumed writer did not commit value");
		} else if(wq_dequeue(queue, WQ_WAIT_NONBLOCKING, &value) != -EAGAIN) {
			panic("test: resumed reader did not consume value");
		}
	}

	if(!queue_destroyed && wq_destroy(queue) != 0)
		panic("test: blocked waiter cleanup destroy failed");
	kobject_put(&thread->object);
	kobject_put(&process->object);
	return 0;
}

static int64_t test_wqueue_blocked_races(void) {
	for(uint32_t writer = 0; writer < 2; writer++) {
		if(run_wqueue_blocked_case(writer, WAIT_RACE_WAKE) != 0
				|| run_wqueue_blocked_case(writer, WAIT_RACE_DESTROY) != 0
				|| run_wqueue_blocked_case(writer, WAIT_RACE_TERMINATE) != 0)
			return -EINVAL;
	}
	return 0;
}

static int64_t test_registration_wake_before_switch(void) {
	atomic_store(&g_wait_hook_action, WAIT_HOOK_REGISTRATION_EARLY_WAKE,
		ATOMIC_RELEASE);
	int64_t result = do_test_ring3(&__ring3_wait_hook,
		incbin_sizeof(ring3_wait_hook), WAIT_RESULT_CONDITION);
	atomic_store(&g_wait_hook_action, WAIT_HOOK_NONE, ATOMIC_RELEASE);
	return result;
}

static int64_t test_registration_token_cancel(void) {
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	atomic_store(&g_wait_hook_action, WAIT_HOOK_TOKEN_CANCEL, ATOMIC_RELEASE);
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_wait_hook,
		incbin_sizeof(ring3_wait_hook), &process);
	if(thread_start(thread) != 0)
		panic("test: token waiter thread_start failed");
	wait_until_thread_blocked(thread);
	wait_token_object_t *token = atomic_load(&g_registration_wait_token,
		ATOMIC_ACQUIRE);
	if(!token || wait_token_object_cancel(token) != 0)
		panic("test: token waiter cancel failed");
	wait_token_object_put(token);
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	int64_t status = wait_for_process_dead(process);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	return status == WAIT_RESULT_CANCELED ? 0 : -EINVAL;
}

static int64_t test_registration_token_terminate(void) {
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	atomic_store(&g_wait_hook_action, WAIT_HOOK_TOKEN_TERMINATE, ATOMIC_RELEASE);
	process_t *process;
	thread_t *thread = create_test_process(&__ring3_wait_hook,
		incbin_sizeof(ring3_wait_hook), &process);
	if(thread_start(thread) != 0)
		panic("test: token termination thread_start failed");
	wait_until_thread_blocked(thread);
	wait_token_object_t *token = atomic_load(&g_registration_wait_token,
		ATOMIC_ACQUIRE);
	if(!token || thread_terminate(thread) != 0)
		panic("test: token waiter terminate failed");
	int64_t status = wait_for_process_dead(process);
	if(wait_token_object_cancel(token) != 0)
		panic("test: detached token cancel failed");
	wait_token_object_put(token);
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	return status == 0 ? 0 : -EINVAL;
}

static int64_t test_wqueue_lifecycle(void) {
	wq_id_t first;
	if(wq_create(2, &first) != 0) panic("test: wqueue create failed");

	ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
	if(wq_dequeue(first, WQ_WAIT_NONBLOCKING, &value) != -EAGAIN
			|| value != IPCBUF_HANDLE_INVALID
			|| wq_enqueue(first, 11, WQ_WAIT_NONBLOCKING) != 0
			|| wq_enqueue(first, 22, WQ_WAIT_NONBLOCKING) != 0
			|| wq_enqueue(first, 33, WQ_WAIT_NONBLOCKING) != -EAGAIN)
		panic("test: wqueue empty/full contract failed");
	if(wq_dequeue(first, WQ_WAIT_NONBLOCKING, &value) != 0 || value != 11
			|| wq_dequeue(first, WQ_WAIT_NONBLOCKING, &value) != 0
			|| value != 22)
		panic("test: wqueue FIFO contract failed");

	if(wq_destroy(first) != 0
			|| wq_enqueue(first, 44, WQ_WAIT_NONBLOCKING) != -EBADF)
		panic("test: destroyed wqueue ID remained valid");

	wq_id_t second;
	if(wq_create(1, &second) != 0 || second == first
			|| wq_destroy(second) != 0)
		panic("test: wqueue slot generation did not advance");
	return 0;
}

static int64_t test_sparse_page_table_reclaim(void) {
	static const uintptr_t addresses[] = {
		0x0000000000400000ULL,
		0x0000000040400000ULL,
		0x0000008000400000ULL,
	};
	uint64_t baseline = buddy_allocated_pages();
	pgd_t *pgd = paging_create_pgd();
	page_t *data = buddy_alloc(ZONE_NORMAL, 0);
	if(!pgd || !data) panic("test: sparse paging allocation failed");
	uint64_t retained = buddy_allocated_pages();

	for(size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); i++)
		if(paging_map_noreplace(pgd, addresses[i],
				pmem_paddr_from_page(data), PAGE_US | PAGE_RW | PAGE_NX) != 0)
			panic("test: sparse paging map failed");
	for(size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); i++)
		if(paging_unmap(pgd, addresses[i]) != 0)
			panic("test: sparse paging unmap failed");

	if(buddy_allocated_pages() != retained)
		panic("test: sparse paging retained empty intermediate tables");
	paging_destroy_user_root(pgd);
	buddy_free(data);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_page_table_allocation_rollback(void) {
	uint64_t baseline = buddy_allocated_pages();
	pgd_t *pgd = paging_create_pgd();
	page_t *data = buddy_alloc(ZONE_NORMAL, 0);
	if(!pgd || !data) panic("test: paging rollback setup failed");
	uint64_t retained = buddy_allocated_pages();
	uintptr_t vaddr = 0x0000004000400000ULL;
	uintptr_t noncanonical = USER_CANONICAL_TOP;
	uintptr_t invalid_phys = 1ULL << g_machine_conf.physical_address_bits;
	uintptr_t translated = 0;
	if(paging_map_noreplace(pgd, vaddr + 1, pmem_paddr_from_page(data),
			PAGE_US | PAGE_RW | PAGE_NX) != -EINVAL
			|| paging_map_noreplace(pgd, vaddr,
				pmem_paddr_from_page(data) + 1,
				PAGE_US | PAGE_RW | PAGE_NX) != -EINVAL
			|| paging_map_noreplace(pgd, noncanonical,
				pmem_paddr_from_page(data), PAGE_US | PAGE_RW | PAGE_NX) != -EINVAL
			|| paging_map_noreplace(pgd, vaddr, invalid_phys,
				PAGE_US | PAGE_RW | PAGE_NX) != -EINVAL
			|| paging_translate(pgd, noncanonical, &translated) != -EINVAL
			|| paging_lookup_pte(pgd, noncanonical) != NULL
			|| buddy_allocated_pages() != retained)
		panic("test: paging accepted an invalid address");

	/* 四级页表的全新用户地址需要三个中间页；逐层验证失败回滚。 */
	for(int32_t successful_allocations = 0;
			successful_allocations < 3; successful_allocations++) {
		paging_test_fail_page_table_alloc_after(successful_allocations);
		if(paging_map_noreplace(pgd, vaddr, pmem_paddr_from_page(data),
				PAGE_US | PAGE_RW | PAGE_NX) != -ENOMEM)
			panic("test: paging allocation injection did not fail at level %d",
				successful_allocations);
		if(buddy_allocated_pages() != retained || paging_lookup_pte(pgd, vaddr))
			panic("test: paging allocation rollback leaked at level %d",
				successful_allocations);
	}

	if(paging_map_noreplace(pgd, vaddr, pmem_paddr_from_page(data),
			PAGE_US | PAGE_RW | PAGE_NX) != 0
			|| paging_unmap(pgd, vaddr) != 0)
		panic("test: paging allocation rollback left damaged tables");
	if(buddy_allocated_pages() != retained)
		panic("test: paging allocation rollback retained tables after repair");

	paging_destroy_user_root(pgd);
	buddy_free(data);

	/* 1 GiB leaf 拆分需要两页；第二页失败时原大页必须保持原样。 */
	pgd = paging_create_pgd();
	page_t *pud_page = buddy_alloc(ZONE_NORMAL, 0);
	data = buddy_alloc(ZONE_NORMAL, 0);
	if(!pgd || !pud_page || !data)
		panic("test: huge paging rollback setup failed");
	pud_page->flags |= PG_PAGETABLE;
	pud_t *pud = (pud_t *)vmem_higher_half_from_page(pud_page);
	memset(pud, 0, MEM_4K);
	uintptr_t huge_vaddr = 0x0000008000000000ULL;
	p4d_t *p4d_e = paging_p4d_offset((p4d_t *)pgd, huge_vaddr);
	*p4d_e = pmem_paddr_from_page(pud_page) | PAGE_P | PAGE_RW | PAGE_US;
	pud_t *pud_e = paging_pud_offset(pud, huge_vaddr);
	page_entry_t huge_entry = PAGE_P | PAGE_RW | PAGE_US | PAGE_PS | PAGE_NX;
	*pud_e = huge_entry;
	retained = buddy_allocated_pages();
	paging_test_fail_page_table_alloc_after(1);
	if(paging_map(pgd, huge_vaddr, pmem_paddr_from_page(data),
			PAGE_US | PAGE_RW | PAGE_NX) != -ENOMEM
			|| *pud_e != huge_entry || buddy_allocated_pages() != retained)
		panic("test: huge paging split was not transactional");
	paging_destroy_user_root(pgd);
	buddy_free(data);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_large_page_translate(void) {
	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	uintptr_t offset = 0x1234;
	uintptr_t translated;
	uint64_t baseline = buddy_allocated_pages();
	if(paging_translate(kernel_pgd,
			vmem_higher_half(MEM_2M) + offset, &translated) != 0
			|| translated != MEM_2M + offset)
		return -EFAULT;
	if(paging_map_noreplace(kernel_pgd,
			vmem_higher_half(MEM_2M), MEM_4K,
			PAGE_RW | PAGE_NX) != -EEXIST
			|| buddy_allocated_pages() != baseline)
		return -ENOMEM;
	return 0;
}

static int64_t test_allocator_contract_and_reclaim(void) {
	static const size_t sizes[] = { 1, 16, 17, 63, 96, 191, 511, 1024 };
	static const uint8_t flags[] = { 0, SLUB_DMA32, SLUB_DMA };
	enum { COPIES = 4, OBJECT_COUNT = 3 * 8 * COPIES };
	void *objects[OBJECT_COUNT];
	slub_cache_t *caches[OBJECT_COUNT];
	uint8_t requested_zones[OBJECT_COUNT];
	size_t count = 0;
	uint64_t baseline = buddy_allocated_pages();

	if(buddy_get_suitable_order((1ULL << BUDDY_MAX_ORDER) + 1) != -E2BIG
			|| kmalloc_get_cache(16, SLUB_DMA | SLUB_DMA32) != NULL
			|| kmalloc_get_cache(16, BIT(7)) != NULL
			|| kmalloc(16, SLUB_DMA | SLUB_DMA32) != NULL
			|| kmalloc(16, BIT(7)) != NULL)
		return -EINVAL;

	for(size_t f = 0; f < sizeof(flags) / sizeof(flags[0]); f++) {
		uint8_t requested_zone = flags[f] == SLUB_DMA ? ZONE_DMA
			: flags[f] == SLUB_DMA32 ? ZONE_DMA32 : ZONE_NORMAL;
		for(size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
			slub_cache_t *cache = kmalloc_get_cache(sizes[s], flags[f]);
			if(!cache) return -ENOMEM;
			for(size_t copy = 0; copy < COPIES; copy++) {
				void *object = kmalloc(sizes[s], flags[f]);
				if(!object || (uintptr_t)object % cache->align != 0)
					return -ENOMEM;
				uint64_t pfn = vmem_higher_half_pfn((uintptr_t)object);
				uint8_t actual_zone = buddy_calc_pfn_zone_id(pfn, 0);
				if(!ZONE_IS_INDEX_VALID(actual_zone)
						|| actual_zone > requested_zone)
					return -ERANGE;
				memset(object, (int)(count ^ 0xa5), sizes[s]);
				objects[count] = object;
				caches[count] = cache;
				requested_zones[count] = requested_zone;
				count++;
			}
		}
	}

	while(count != 0) {
		count--;
		uintptr_t pfn = vmem_higher_half_pfn((uintptr_t)objects[count]);
		if(caches[count]->zone != requested_zones[count]
				|| buddy_calc_pfn_zone_id(pfn, 0) > requested_zones[count])
			return -ERANGE;
		kfree(objects[count]);
	}

	for(uint8_t order = 0; order <= 3; order++) {
		page_t *page = buddy_alloc(ZONE_NORMAL, order);
		if(!page || !(page->flags & PG_BUDDY_ALLOCATED)
				|| (page->flags & PG_BUDDY))
			return -ENOMEM;
		buddy_free(page);
		if(page->flags & PG_BUDDY_ALLOCATED) return -EFAULT;
	}

	/* DMA cache 没有常驻使用者，可确定下一次分配必须扩展 backing slab。 */
	slub_cache_t *oom_cache = kmalloc_get_cache(1024, SLUB_DMA);
	if(!oom_cache) return -ENOMEM;
	irq_flags_t cache_irq_flags = irq_spinlock_acquire(&oom_cache->lock);
	bool cache_empty = list_empty(&oom_cache->partial_slabs)
		&& list_empty(&oom_cache->full_slabs);
	irq_spinlock_release(&oom_cache->lock, cache_irq_flags);
	if(!cache_empty) return -EBUSY;

	uint64_t oom_baseline = buddy_allocated_pages();
	slub_test_fail_next_extend(oom_cache);
	if(slub_allocate(oom_cache) != NULL
			|| buddy_allocated_pages() != oom_baseline)
		return -ENOMEM;
	void *recovery = slub_allocate(oom_cache);
	if(!recovery) return -ENOMEM;
	slub_free(recovery);
	if(buddy_allocated_pages() != oom_baseline) return -ENOMEM;

	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

typedef struct {
	const char *name;
	int64_t (*run)(void);
	uint32_t min_cpus;
} test_case_t;

static const test_case_t g_tests[] = {
	{ "smoke",             test_smoke, 1 },
	{ "thread_v2_tls",     test_thread_v2_tls, 1 },
	{ "process_wait",      test_process_wait, 1 },
	{ "process_wait_dead_terminate", test_process_wait_dead_terminate, 1 },
	{ "process_wait_revoke_terminate", test_process_wait_revoke_terminate, 1 },
	{ "phase4_registry",   test_phase4_registry_spawn, 2 },
	{ "phase4_faults",     test_phase4_resource_endpoint_faults, 1 },
	{ "copy_to_user",      test_copy_to_user, 1 },
	{ "phase3_nonblocking", test_phase3_nonblocking, 1 },
	{ "futex_abi",         test_futex_abi, 1 },
	{ "futex_fifo_count",  test_futex_fifo_count, 2 },
	{ "futex_unmap_remap", test_futex_unmap_remap, 2 },
	{ "futex_as_isolation", test_futex_address_space_isolation, 2 },
	{ "futex_death_cleanup", test_futex_death_cleanup, 2 },
	{ "endpoint_blocking", test_endpoint_blocking, 2 },
	{ "endpoint_owner_exit", test_endpoint_owner_last_thread_exit, 2 },
	{ "kernel_half_fault", test_kernel_half_fault, 1 },
	{ "sealed_write",      test_sealed_write, 1 },
	{ "nx_stack_exec",     test_nx_stack_exec, 1 },
	{ "self_unmap_return", test_self_unmap_code_return, 1 },
	{ "self_stack_return", test_self_protect_stack_return, 1 },
	{ "ud",                test_ud, 1 },
	{ "gp",                test_gp, 1 },
	{ "multithread",       test_multithread, 1 },
	{ "remote_stop",       test_remote_stop, 2 },
	{ "thread_reap_resident", test_thread_reap_while_address_space_resident, 2 },
	{ "remote_tlb",        test_remote_tlb_shootdown, 2 },
	{ "cooperative_tlb",   test_cooperative_tlb_service, 1 },
	{ "capability_probe",  test_capability_probe, 1 },
	{ "mapped_cap_exit",   test_mapped_cap_exit, 1 },
	{ "remote_map_gate",   test_remote_map_operation_gate, 1 },
	{ "protect_rollback",  test_memory_protect_rollback, 1 },
	{ "memory_op_gate",    test_memory_object_operation_gate, 1 },
	{ "inert_terminate",   test_inert_process_terminate, 1 },
	{ "inert_cap_close",   test_inert_thread_capability_close, 1 },
	{ "start_revalidate",  test_thread_start_revalidates_context, 1 },
	{ "cap_install_fail",  test_thread_capability_install_failure_reap, 1 },
	{ "thread_create_unwind", test_thread_create_failure_unwind, 1 },
	{ "dead_inspect",      test_dead_process_inspect_and_operation_gate, 1 },
	{ "as_last_release",   test_address_space_last_release_handoff, 1 },
	{ "sched_commit_exit", test_scheduler_commit_exit, 1 },
	{ "wait_early_wake",   test_registration_wake_before_switch, 1 },
	{ "wait_token_cancel", test_registration_token_cancel, 1 },
	{ "wait_token_terminate", test_registration_token_terminate, 1 },
	{ "wqueue_blocked",    test_wqueue_blocked_races, 2 },
	{ "wqueue_lifecycle",  test_wqueue_lifecycle, 1 },
	{ "sparse_pt_reclaim", test_sparse_page_table_reclaim, 1 },
	{ "pt_alloc_rollback", test_page_table_allocation_rollback, 1 },
	{ "large_pt_translate", test_large_page_translate, 1 },
	{ "allocator_reclaim", test_allocator_contract_and_reclaim, 1 },
	{ "console_lifecycle", test_console_lifecycle, 1 },
};

static const size_t g_test_count = sizeof(g_tests) / sizeof(g_tests[0]);

static uint32_t g_rng;
static void rng_seed(void) {
	g_rng = (uint32_t)QEMU_TEST_SEED;
}
static uint32_t rng_next(void) {
	g_rng = g_rng * 1664525 + 1013904223;
	return g_rng;
}

void integration_test_inject(uint32_t point) {
	if(!(QEMU_TEST_INJECT_MASK & point)) return;
	uint64_t sequence = atomic_fetch_add(
		&g_inject_sequence, 1, ATOMIC_RELAXED);
	uint64_t value = sequence ^ ((uint64_t)QEMU_TEST_SEED << 32)
		^ ((uint64_t)point << 16) ^ per_cpu->apic_id;
	value ^= value >> 30;
	value *= 0xbf58476d1ce4e5b9ULL;
	value ^= value >> 27;
	uint32_t pauses = (uint32_t)(value & 0x1f);
	while(pauses-- != 0) asm volatile("pause");
}

void qemu_test_sched_commit_hook(void) {
	process_t *process = atomic_load(&g_commit_exit_process, ATOMIC_ACQUIRE);
	if(!process || !per_cpu->sched_next_thread
			|| per_cpu->sched_next_thread->process != process)
		return;
	if(atomic_fetch_add(&g_commit_exit_seen, 1, ATOMIC_ACQ_REL) != 0) return;
	if(!process_begin_exit(process, -ECANCELED))
		panic("test: commit hook could not begin process exit");
	sched_terminate_process_threads(process);
}

void qemu_test_address_space_last_release_hook(void) {
	uint32_t expected = 1;
	if(!atomic_compare_exchange_strong(&g_last_release_reap_armed, &expected, 0,
			ATOMIC_ACQ_REL, ATOMIC_RELAXED))
		return;
	process_reap(CAP_TABLE_DEFAULT_QUOTA);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	atomic_store(&g_last_release_reap_seen, 1, ATOMIC_RELEASE);
}

void qemu_test_formal_wait_callback_hook(bool dependency) {
	uint32_t expected = dependency ? FORMAL_WAIT_CALLBACK_DEPENDENCY
		: FORMAL_WAIT_CALLBACK_SOURCE;
	if(atomic_load(&g_formal_wait_callback_kind, ATOMIC_ACQUIRE) != expected)
		return;
	if(atomic_fetch_add(&g_formal_wait_callback_fired, 1, ATOMIC_ACQ_REL) != 0)
		panic("test: formal wait callback hook fired more than once");
	thread_t *thread = atomic_load(&g_formal_wait_callback_thread,
		ATOMIC_ACQUIRE);
	if(!thread || thread_terminate(thread) != 0)
		panic("test: formal wait callback could not terminate caller");
}

void qemu_test_thread_create_fault_arm(uint32_t point) {
	atomic_store(&g_thread_create_fault, point, ATOMIC_RELEASE);
}

bool qemu_test_thread_create_fault(uint32_t point, process_t *process) {
	uint32_t expected = point;
	if(!atomic_compare_exchange_strong(&g_thread_create_fault, &expected, 0,
			ATOMIC_ACQ_REL, ATOMIC_RELAXED))
		return false;
	if(point == TEST_THREAD_CREATE_FAULT_PROCESS_DYING
			&& !process_begin_exit(process, -ECANCELED))
		panic("test: could not inject process DYING thread-create revalidation");
	qemu_test_phase4_fault_hit(point == TEST_THREAD_CREATE_FAULT_KERNEL_STACK
		? PHASE4_FAULT_THREAD_STACK : PHASE4_FAULT_THREAD_REVALIDATE);
	return true;
}

void qemu_test_phase4_fault_hit(uint32_t point) {
	atomic_fetch_or(&g_phase4_fault_hits, point, ATOMIC_RELAXED);
}

uint32_t qemu_test_phase4_fault_hits(void) {
	return atomic_load(&g_phase4_fault_hits, ATOMIC_ACQUIRE);
}
static void shuffle_tests(test_case_t *tests, size_t n) {
	for(size_t i = n - 1; i > 0; i--) {
		size_t j = rng_next() % (i + 1);
		if(i != j) {
			test_case_t tmp = tests[i];
			tests[i] = tests[j];
			tests[j] = tmp;
		}
	}
}

static uint32_t test_order_hash(const test_case_t *tests, size_t n) {
	uint32_t hash = 2166136261U;
	for(size_t i = 0; i < n; i++) {
		const char *name = tests[i].name;
		while(*name) {
			hash ^= (uint8_t)*name++;
			hash *= 16777619U;
		}
	}
	return hash;
}

[[noreturn]] void integration_test_run(void) {
	if(slub_create_cache(16, 0, ZONE_NORMAL, NULL, NULL) != NULL
			|| slub_create_cache(16, 8, ZONE_MAX + 1, NULL, NULL) != NULL)
		panic("test: SLUB accepted an invalid cache contract");
	slub_cache_t *alignment_cache = kmalloc_get_cache(96, 0);
	void *alignment_probes[48];
	if(!alignment_cache || alignment_cache->align != 32
			|| alignment_cache->actual_size != 96)
		panic("test: kmalloc natural alignment contract failed");
	for(size_t i = 0; i < 48; i++) {
		alignment_probes[i] = kmalloc(96, 0);
		if(!alignment_probes[i]
				|| (uintptr_t)alignment_probes[i] % alignment_cache->align != 0)
			panic("test: kmalloc natural alignment allocation failed");
	}
	for(size_t i = 0; i < 48; i++) kfree(alignment_probes[i]);

	rng_seed();
	uint32_t online_cpus = 0;
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if(atomic_load(&cpu->flags, ATOMIC_ACQUIRE) & CPU_STARTED)
			online_cpus++;
	}

#if (QEMU_TEST_INJECT_MASK & 0x80000000U)
	printk("test: triggering fatal-stop probe cpus=%u\n", online_cpus);
	panic("test: fatal-stop probe");
#endif

	uint64_t start_pages = buddy_allocated_pages();
	printk("test: running %d iterations (start=%lu pages, %zu tests, cpus=%u "
		"seed=%u inject=%x)\n", TEST_ITERATIONS, start_pages, g_test_count,
		online_cpus, (uint32_t)QEMU_TEST_SEED, (uint32_t)QEMU_TEST_INJECT_MASK);

	uint32_t total_failures = 0;
	uint32_t total_executed = 0;
	uint32_t total_skipped = 0;
	test_case_t queue[64];
	if(g_test_count > sizeof(queue) / sizeof(queue[0]))
		panic("test: too many tests for queue");

	for(int iter = 0; iter < TEST_ITERATIONS; iter++) {
		uint64_t iter_baseline = buddy_allocated_pages();
		memcpy(queue, g_tests, sizeof(g_tests));
		shuffle_tests(queue, g_test_count);
		atomic_store(&g_current_iteration, iter, ATOMIC_RELEASE);
		atomic_store(&g_current_order_hash,
			test_order_hash(queue, g_test_count), ATOMIC_RELEASE);
		for(size_t i = 0; i < g_test_count; i++) {
			test_case_t *t = &queue[i];
			if(online_cpus < t->min_cpus) {
				total_skipped++;
				printk("  [SKIP] iter=%d test=%s min_cpus=%u online_cpus=%u\n",
					iter, t->name, t->min_cpus, online_cpus);
				continue;
			}
			total_executed++;
			atomic_store(&g_current_test_index, i, ATOMIC_RELEASE);
			g_current_test_name = t->name;
			integration_test_inject(TEST_INJECT_BOUNDARY);
			uint64_t test_baseline = buddy_allocated_pages();
			int64_t result = t->run();
			/* Physical reclaim spans scheduler, process, and kobject queues. */
			bool reclaimed = test_drain_deferred_reclaim(test_baseline);
			if(result == 0 && !reclaimed) result = -ENOMEM;
			if(result != 0) {
				total_failures++;
				printk("  [FAIL] iter=%d test=%s result=%ld seed=%u inject=%x\n",
					iter, t->name, result, (uint32_t)QEMU_TEST_SEED,
					(uint32_t)QEMU_TEST_INJECT_MASK);
			}
		}
		g_current_test_name = NULL;

		(void)test_drain_deferred_reclaim(iter_baseline);
		uint64_t iter_final = buddy_allocated_pages();
		if(iter_final != iter_baseline)
			printk("  [WARN] iteration %d leaked %ld pages\n", iter,
				(int64_t)(iter_final - iter_baseline));

		printk("iteration %d/%d (failures=%u)\n",
			iter + 1, TEST_ITERATIONS, total_failures);
	}

	uint64_t final_pages = buddy_allocated_pages();
	uint64_t cooperative_tlb = paging_test_cooperative_services();
	uint32_t phase4_fault_hits = qemu_test_phase4_fault_hits();
	bool passed = total_failures == 0 && final_pages == start_pages
		&& phase4_fault_hits == PHASE4_FAULT_EXPECTED;
	printk("phase4-fault-gate: qemu hook_hits=%x expected=%x %s\n",
		phase4_fault_hits, PHASE4_FAULT_EXPECTED,
		phase4_fault_hits == PHASE4_FAULT_EXPECTED ? "PASS" : "FAIL");

	printk("test: complete iterations=%d executed=%u skipped=%u failures=%u "
		"pages=%lu/%lu cooperative_tlb=%lu seed=%u inject=%x %s\n",
		TEST_ITERATIONS,
		total_executed, total_skipped, total_failures,
		final_pages, start_pages, cooperative_tlb, (uint32_t)QEMU_TEST_SEED,
		(uint32_t)QEMU_TEST_INJECT_MASK,
		passed ? "PASS" : "FAIL");

	io_write32(QEMU_DEBUG_EXIT_PORT,
		passed ? QEMU_TEST_PASS : QEMU_TEST_FAIL);
	while(1) asm volatile("hlt");
}

#endif
