#include <kernel/integration_test.h>

#ifdef QEMU_INTEGRATION_TEST

#include "../../arch/x86_64/integration/runner.h"
#include "../../arch/x86_64/integration/qemu_backend.h"
#include "../../arch/x86_64/integration/guest_loader.h"
#include <integration/hooks.h>
#include <integration/manifest.h>
#include <integration/platform.h>
#include <integration/catalog.h>
#include <integration/smoke_supervisor.h>

#include <kernel/clocksource.h>
#include <kernel/address_space_mapping.h>
#include <kernel/capability.h>
#include <kernel/cpu.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>
#include <mm/buddy.h>
#include <mm/kmalloc.h>
#include <mm/memory_object.h>
#include <mm/slub.h>
#include <mm/vmem.h>

#include <kernel/panic.h>
#include <utils/memutils.h>

#define TEST_CODE_VADDR 0x0000000000400000ULL
#define TEST_REMAP_PROBE_VADDR 0x0000000000600000ULL
#define TEST_STACK_PAGES 4
#define TEST_STACK_BASE (USER_VADDR_MAX - TEST_STACK_PAGES * MEM_4K)
#define TEST_STACK_ALIGNMENT 16

#define TEST_WATCHDOG_TIMEOUT (5 * TIME_1S)
#define TEST_REAPER_BUDGET 8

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

incbin_extern(ring3_phase3_nonblocking);
incbin_extern(ring3_registry_broker);
incbin_extern(ring3_process_wait);
incbin_extern(ring3_common_abi);
incbin_extern(ring3_smoke_supervisor);

static memory_object_t *test_map_control_page(process_t *process,
	volatile uint64_t **out_words);

[[noreturn]] void integration_test_panic_exit(uintptr_t transport_status) {
	integration_test_qemu_backend.panic_exit(transport_status);
	__builtin_unreachable();
}

static volatile uint64_t g_inject_sequence;
static integration_test_environment_t g_test_environment;
static volatile uint32_t g_phase4_fault_hits;

static int bootstrap_descriptor_validate(
		const bootstrap_descriptor_t *descriptor) {
	if(!descriptor || descriptor->size < sizeof(*descriptor)) return -EINVAL;
	if(descriptor->version != BOOTSTRAP_DESCRIPTOR_VERSION
			|| descriptor->flags != 0)
		return -ENOTSUP;
	if(!address_space_user_range_allowed(descriptor->entry, 1)) return -EFAULT;
	if(descriptor->stack_base != TEST_STACK_BASE
			|| descriptor->stack_size != TEST_STACK_PAGES * MEM_4K)
		return -EINVAL;
	if(descriptor->stack_pointer != descriptor->stack_base
			+ descriptor->stack_size - TEST_STACK_ALIGNMENT)
		return -EINVAL;
	return 0;
}

static thread_t *create_test_process_internal(const void *image,
		size_t image_size, process_t **process_out, bool install_self_caps,
		memory_object_t **code_out, bool needs_domain) {
	resource_domain_t *root_domain = NULL;
	resource_domain_t *test_domain = NULL;
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t category = 0; category < RESOURCE_CATEGORY_COUNT; category++)
		quotas[category] = 1024 * 1024;
	quotas[RESOURCE_CHILD_DOMAINS] = 64;
	quotas[RESOURCE_PROCESSES] = 64;
	quotas[RESOURCE_THREADS] = 64;
	quotas[RESOURCE_CAP_ENTRIES] = CAP_TABLE_DEFAULT_QUOTA;
	if(resource_domain_create_root(&root_domain) != 0
			|| resource_domain_create_child(root_domain, quotas,
				0x54455354, &test_domain) != 0)
		panic("test: failed to create resource domain");
	process_t *process;
	uint64_t audit_cookie = image == &__ring3_common_abi
		? 0x434f4d4d4f4e4142ULL : 0;
	if(process_create_in_domain(test_domain, audit_cookie, &process) != 0)
		panic("test: failed to create process");
	needs_domain = needs_domain || image == &__ring3_process_wait
		|| image == &__ring3_phase3_nonblocking
		|| image == &__ring3_registry_broker;
	if(needs_domain) {
		cap_handle_t domain_handle;
		if(capability_install(&process->capabilities, &test_domain->object,
				ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_MASK,
				CAP_ENTRY_DELEGATABLE,
				&domain_handle) != 0 || domain_handle != cap_handle_make(1, 1))
			panic("test: failed to install smoke resource domain");
	}
	kobject_put(&test_domain->object);
	kobject_put(&root_domain->object);

	memory_object_t *code = integration_test_load_flat_guest_image(process,
		image, image_size, TEST_CODE_VADDR);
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
		uint32_t first_slot = 1;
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
		NULL, false);
}

thread_t *integration_test_platform_create_guest_process_full(const void *image,
		size_t image_size, process_t **process_out, bool install_self_caps,
		memory_object_t **code_out, bool needs_domain) {
	return create_test_process_internal(image, image_size, process_out,
		install_self_caps, code_out, needs_domain);
}

thread_t *integration_test_platform_create_guest_process(const void *image,
		size_t image_size, process_t **process_out) {
	return create_test_process_internal(image, image_size, process_out, false,
		NULL, true);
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

thread_t *integration_test_platform_create_additional_thread(process_t *process,
		uintptr_t stack_base) {
	return create_additional_test_thread(process, stack_base);
}

static int64_t wait_for_process_dead(process_t *process) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(clocksource_ns() < deadline) {
		kernel_reap_deferred(TEST_REAPER_BUDGET);
		if(process_state_load(process) == PROCESS_DEAD) {
			/* Operation detach, association put, and retire are separate queues. */
			for(uint32_t pass = 0; pass < 4; pass++)
				kernel_reap_deferred(TEST_REAPER_BUDGET);
			return process->exit_status;
		}
		asm volatile("hlt");
	}
	printk("test: process timeout state=%u as=%u threads=%u live=%u\n",
		process_state_load(process),
		address_space_state_load(&process->address_space),
		atomic_load(&process->thread_count, ATOMIC_ACQUIRE),
		atomic_load(&process->live_thread_count, ATOMIC_ACQUIRE));
	char injections[INTEGRATION_TEST_INJECTION_FORMAT_MAX];
	if(!integration_test_injections_format(&g_test_environment.injections,
			injections, sizeof(injections)))
		panic("test: failed to format injections");
	printk("test: replay iter=%u index=%u test=%s order=%x seed=%u "
		"inject=%s inject_seq=%lu\n",
		atomic_load(&g_test_environment.progress.current_iteration,
			ATOMIC_ACQUIRE),
		atomic_load(&g_test_environment.progress.current_test_index,
			ATOMIC_ACQUIRE),
		g_test_environment.progress.current_test_name
			? g_test_environment.progress.current_test_name : "none",
		atomic_load(&g_test_environment.progress.current_order_hash,
			ATOMIC_ACQUIRE),
		g_test_environment.seed, injections,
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

int64_t integration_test_platform_wait_process_death(process_t *process) {
	return wait_for_process_dead(process);
}

static bool test_drain_deferred_reclaim_internal(uint64_t baseline,
		bool require_wait_quiescence) {
	uint64_t deadline = clocksource_ns() + TEST_WATCHDOG_TIMEOUT;
	while(clocksource_ns() < deadline) {
		if(buddy_allocated_pages() == baseline
				&& (!require_wait_quiescence
					|| wait_operation_pending() == 0))
			return true;
		/* Remote switch commit may be the final owner of an exited stack. */
		sched_reschedule_all();
		kernel_reap_deferred(TEST_REAPER_BUDGET);
		/* Page equality alone is not a deferred-cleanup quiescence predicate. */
		if(buddy_allocated_pages() == baseline
				&& (!require_wait_quiescence
					|| wait_operation_pending() == 0))
			return true;
		asm volatile("hlt");
	}
	return buddy_allocated_pages() == baseline
		&& (!require_wait_quiescence || wait_operation_pending() == 0);
}

static bool test_drain_deferred_reclaim(uint64_t baseline) {
	return test_drain_deferred_reclaim_internal(baseline, false);
}

static bool test_drain_deferred_reclaim_quiescent(uint64_t baseline) {
	return test_drain_deferred_reclaim_internal(baseline, true);
}

bool integration_test_platform_drain_reclaim(uint64_t baseline) {
	return test_drain_deferred_reclaim(baseline);
}

bool integration_test_platform_drain_reclaim_quiescent(uint64_t baseline) {
	return test_drain_deferred_reclaim_quiescent(baseline);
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

int64_t integration_test_platform_run_guest(const void *image,
		size_t image_size, int64_t expected_exit) {
	return do_test_ring3(image, image_size, expected_exit);
}

int64_t integration_test_platform_run_supervised_smoke(const void *payload,
		size_t payload_length) {
	if(!payload || payload_length == 0
			|| payload_length > INTEGRATION_SMOKE_PAYLOAD_MAX_SIZE)
		panic("test: invalid supervised smoke payload");
	resource_domain_t *root_domain = NULL;
	resource_domain_t *supervisor_domain = NULL;
	resource_domain_t *child_domain = NULL;
	uint64_t child_quotas[RESOURCE_CATEGORY_COUNT];
	uint64_t supervisor_quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t category = 0; category < RESOURCE_CATEGORY_COUNT; category++) {
		child_quotas[category] = 1024 * 1024;
		supervisor_quotas[category] = 2 * 1024 * 1024;
	}
	child_quotas[RESOURCE_CHILD_DOMAINS] = 64;
	child_quotas[RESOURCE_PROCESSES] = 64;
	child_quotas[RESOURCE_THREADS] = 64;
	child_quotas[RESOURCE_CAP_ENTRIES] = 32;
	supervisor_quotas[RESOURCE_CHILD_DOMAINS] = 65;
	supervisor_quotas[RESOURCE_PROCESSES] = 65;
	supervisor_quotas[RESOURCE_THREADS] = 65;
	supervisor_quotas[RESOURCE_CAP_ENTRIES]
		= child_quotas[RESOURCE_CAP_ENTRIES] + CAP_TABLE_DEFAULT_QUOTA;
	if(resource_domain_create_root(&root_domain) != 0
			|| resource_domain_create_child(root_domain, supervisor_quotas,
				0x5355504552564953ULL, &supervisor_domain) != 0
			|| resource_domain_create_child(supervisor_domain, child_quotas,
				0x534d4f4b45444f4dULL, &child_domain) != 0)
		panic("test: failed to create supervised smoke domains");

	process_t *process;
	if(process_create_in_domain(supervisor_domain, 0, &process) != 0)
		panic("test: failed to create smoke supervisor process");
	process->integration_smoke_child_factory_authorized = true;
	cap_handle_t domain_handle;
	uint64_t domain_rights
		= ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE;
	if(capability_install(&process->capabilities, &child_domain->object,
			domain_rights, CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
			&domain_handle) != 0
			|| domain_handle != INTEGRATION_SMOKE_DOMAIN_HANDLE)
		panic("test: failed to install smoke child domain source");
	kobject_put(&child_domain->object);
	kobject_put(&supervisor_domain->object);
	kobject_put(&root_domain->object);

	memory_object_t *code = integration_test_load_flat_guest_image(process,
		&__ring3_smoke_supervisor, incbin_sizeof(ring3_smoke_supervisor),
		INTEGRATION_TEST_CODE_VADDR);
	memory_object_t *stack;
	if(memory_object_create(INTEGRATION_TEST_STACK_PAGES * MEM_4K, &stack) != 0
			|| memory_object_commit(stack) != 0
			|| memory_object_map_fixed(&process->address_space, stack,
				INTEGRATION_TEST_STACK_BASE,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: failed to map smoke supervisor stack");
	memory_object_t *payload_object = integration_test_map_readonly_guest_data(
		process, payload, payload_length,
		INTEGRATION_SMOKE_SUPERVISOR_PAYLOAD_VADDR);
	if(memory_object_protect(payload_object,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != -EPERM)
		panic("test: supervised smoke payload regained WRITE");
	kobject_put(&code->object);
	kobject_put(&stack->object);
	kobject_put(&payload_object->object);

	thread_start_context_t context = {
		.instruction_pointer = INTEGRATION_TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - INTEGRATION_TEST_STACK_ALIGNMENT,
		.stack_base = INTEGRATION_TEST_STACK_BASE,
		.stack_size = INTEGRATION_TEST_STACK_PAGES * MEM_4K,
	};
	thread_t *thread;
	if(thread_create(process, &context, &thread) != 0)
		panic("test: failed to create smoke supervisor thread");
	thread->saved_context->regs.rdi
		= INTEGRATION_SMOKE_SUPERVISOR_PAYLOAD_VADDR;
	thread->saved_context->regs.rsi = payload_length;
	if(thread_start(thread) != 0)
		panic("test: smoke supervisor thread_start failed");
	kobject_put(&thread->object);
	int64_t status = wait_for_process_dead(process);
	if(status == 0)
		printk("test: supervisor spawned runtime smoke verified\n");
	else
		printk("test: smoke supervisor exit status=%ld reason=%u flags=%x\n",
			status, process->exit_record.reason, process->exit_record.flags);
	kobject_put(&process->object);
	if(status == -EAGAIN) return -EAGAIN;
	return status == 0 ? 0 : -EINVAL;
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

memory_object_t *integration_test_platform_map_control_page(process_t *process,
		volatile uint64_t **out_words) {
	return test_map_control_page(process, out_words);
}

void integration_test_inject(integration_test_injection_id_t id) {
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	if(!config || !integration_test_injection_enabled(id)) return;
	uint64_t sequence = atomic_fetch_add(
		&g_inject_sequence, 1, ATOMIC_RELAXED);
	uint64_t value = sequence ^ ((uint64_t)config->seed << 32)
		^ ((uint64_t)(id + 1) << 16) ^ per_cpu->apic_id;
	value ^= value >> 30;
	value *= 0xbf58476d1ce4e5b9ULL;
	value ^= value >> 27;
	uint32_t pauses = (uint32_t)(value & 0x1f);
	while(pauses-- != 0) asm volatile("pause");
}

void integration_test_phase4_fault_hit(uint32_t point) {
	atomic_fetch_or(&g_phase4_fault_hits, point, ATOMIC_RELAXED);
}

uint32_t integration_test_phase4_fault_hits(void) {
	return atomic_load(&g_phase4_fault_hits, ATOMIC_ACQUIRE);
}

static void integration_test_inject_boundary(void) {
	integration_test_inject(INTEGRATION_TEST_INJECTION_BOUNDARY);
}

[[noreturn]] void integration_test_common_arch_run(void) {
	integration_test_device_init();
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
	uint32_t online_cpus = 0;
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if(atomic_load(&cpu->flags, ATOMIC_ACQUIRE) & CPU_STARTED)
			online_cpus++;
	}

	const integration_test_runtime_config_t *runtime_config =
		integration_test_runtime_config();
	if(!runtime_config)
		panic("test: runtime manifest is unavailable");
	if(integration_test_injection_enabled(
			INTEGRATION_TEST_INJECTION_FATAL_UART_BUSY)) {
		printk("test: triggering fatal UART busy probe cpus=%u\n", online_cpus);
		panic("test: fatal UART busy probe");
	}
	if(integration_test_injection_enabled(INTEGRATION_TEST_INJECTION_FATAL_STOP)) {
		printk("test: triggering fatal-stop probe cpus=%u\n", online_cpus);
		panic("test: fatal-stop probe");
	}
	g_test_environment = (integration_test_environment_t) {
		.backend = &integration_test_qemu_backend,
		.profile = integration_test_catalog_selected_profile(),
		.iterations = runtime_config->iterations,
		.seed = runtime_config->seed,
		.injections = runtime_config->injections,
		.online_cpus = online_cpus,
	};
	integration_test_environment_install(&g_test_environment);
	char injections[INTEGRATION_TEST_INJECTION_FORMAT_MAX];
	if(!integration_test_injections_format(&g_test_environment.injections,
			injections, sizeof(injections)))
		panic("test: failed to format injections");
	printk("boot_dump.v1 guest.test backend=%s profile=%s iterations=%u "
		"seed=%u inject=%s\n", g_test_environment.backend->name,
		g_test_environment.profile->name, g_test_environment.iterations,
		g_test_environment.seed, injections);

	integration_test_runner_config_t config = {
		.environment = &g_test_environment,
		.inject_boundary = integration_test_inject_boundary,
		.drain_reclaim = test_drain_deferred_reclaim,
		.drain_reclaim_quiescent = test_drain_deferred_reclaim_quiescent,
	};
	integration_test_runner_run(&config);
}

#endif
