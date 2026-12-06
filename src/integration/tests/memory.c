#include <integration/framework.h>
#include <integration/platform.h>

#include <kernel/process.h>
#include <kernel/quota_domain.h>
#include <kernel/sched.h>
#include <kernel/log.h>
#include <mm/buddy.h>
#include <mm/kmalloc.h>
#include <kernel/memory_capability.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>
#include <kernel/panic.h>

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

static int64_t test_copyout_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		ring3_copy_to_user_image,
		(uintptr_t)&__end_ring3_copy_to_user
			- (uintptr_t)ring3_copy_to_user_image,
		&process, false, NULL, false);
	if(thread_start(thread) != 0) panic("test: copyout-reclaim thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	/* guest先核RW写入和两次EFAULT，再正常退出；不把copyout修复当用户异常终止。 */
	bool recovered = status == 0 && process->exit_record.reason
			== ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
		&& process->exit_record.status == 0
		&& process->exit_record.fault_vector == 0
		&& process->exit_record.fault_address == 0;
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& !process->address_space.pgd
		&& list_empty(&process->address_space.mappings)
		&& !process->quota_account
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0;
	printk("test: copyout-reclaim recovered=%u dead=%u status=%lld\n",
		recovered, dead_valid, (long long)process->exit_record.status);
	kobject_put(&process->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(!recovered || !dead_valid) return -EINVAL;
	printk("test: copyout-reclaim DEAD/page-baseline PASS\n");
	return 0;
}

static int64_t test_sealed_fault_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	uint8_t seals = MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL;
	/* 无额外code引用的一轮保留真实last-reference回收路径。 */
	for(unsigned retain_code = 0; retain_code < 2; retain_code++) {
		process_t *process;
		memory_object_t *code = NULL;
		thread_t *thread = integration_test_platform_create_guest_process_full(
			&__ring3_write_code, incbin_sizeof(ring3_write_code), &process,
			false, retain_code ? &code : NULL, false);
		if(code) {
			irq_flags_t flags = ranked_spinlock_acquire(&code->lock);
			bool prepared = code->committed && code->nr_pages == 1
				&& (memory_object_seal_at(code, 0) & seals) == seals
				&& !list_empty(&code->mappings)
				&& atomic_load(&code->object.strong_refs, ATOMIC_ACQUIRE) == 2;
			ranked_spinlock_release(&code->lock, flags);
			if(!prepared) panic("test: sealed-fault code setup failed");
		}
		if(thread_start(thread) != 0) panic("test: sealed-fault thread start failed");
		kobject_put(&thread->object);
		int64_t status = integration_test_platform_wait_process_death(process);
		bool fault_valid = status == -INTERRUPT_VECTOR_PAGE_FAULT
			&& process->exit_record.reason == ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT
			&& process->exit_record.fault_vector == INTERRUPT_VECTOR_PAGE_FAULT
			&& process->exit_record.fault_address == INTEGRATION_TEST_CODE_VADDR
			&& process->exit_record.fault_instruction_pointer == INTEGRATION_TEST_CODE_VADDR;
		bool dead_valid = process_state_load(process) == PROCESS_DEAD
			&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
			&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
			&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
			&& !process->address_space.pgd && !process->quota_account
			&& list_empty(&process->address_space.mappings);
		bool code_valid = true;
		if(code) {
			irq_flags_t flags = ranked_spinlock_acquire(&code->lock);
			uint32_t code_refs = atomic_load(&code->object.strong_refs, ATOMIC_ACQUIRE);
			bool mappings_empty = list_empty(&code->mappings);
			bool idle = !code->committing && !code->active_operations;
			bool sealed = (memory_object_seal_at(code, 0) & seals) == seals;
			const volatile uint8_t *bytes = (const volatile uint8_t *)
				vmem_higher_half_from_page(memory_object_page_at(code, 0));
			bool unchanged = bytes[0] == *(const uint8_t *)&__ring3_write_code;
			code_valid = code_refs == 1 && mappings_empty && idle && sealed && unchanged;
			ranked_spinlock_release(&code->lock, flags);
			printk("test: sealed-fault code refs=%u mappings_empty=%u idle=%u sealed=%u unchanged=%u valid=%u\n",
				code_refs, mappings_empty, idle, sealed, unchanged, code_valid);
			/* code_out交付creator引用；最终put后不再读取code或其page。 */
			kobject_put(&code->object);
		}
		printk("test: sealed-fault observer=%u fault=%u dead=%u code=%u\n",
			retain_code, fault_valid, dead_valid, code_valid);
		kobject_put(&process->object);
		if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
		if(!fault_valid || !dead_valid || !code_valid) return -EINVAL;
		printk("test: sealed-fault observer=%u DEAD/page-baseline PASS\n", retain_code);
	}
	return 0;
}

static int64_t test_nx_fault_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	/* 不额外保留code/stack引用，沿用原guest的mapping最后引用释放路径。 */
	thread_t *thread = integration_test_platform_create_guest_process_full(
		&__ring3_exec_stack, incbin_sizeof(ring3_exec_stack), &process,
		false, NULL, false);
	if(thread_start(thread) != 0) panic("test: nx-fault thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	/* 初始RSP减去guest的16字节局部区；CALL压返回地址但执行目标不变。 */
	uintptr_t target = ZERO_USER_VADDR_MAX - INTEGRATION_TEST_STACK_ALIGNMENT - 16;
	bool fault_valid = status == -INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.reason == ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT
		&& process->exit_record.fault_vector == INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.fault_address == target
		&& process->exit_record.fault_instruction_pointer == target;
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd && !process->quota_account
		&& list_empty(&process->address_space.mappings);
	printk("test: nx-fault fault=%u dead=%u\n", fault_valid, dead_valid);
	kobject_put(&process->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(!fault_valid || !dead_valid) return -EINVAL;
	printk("test: nx-fault DEAD/page-baseline PASS\n");
	return 0;
}

static int64_t run_self_return_reclaim(const void *image, size_t image_size) {
	uint64_t baseline = buddy_allocated_pages();
	/* 两个真实消费者均以INT后的UD2结尾，saved RIP指向该末尾指令。 */
	const uint8_t *bytes = image;
	if(image_size < 2 || bytes[image_size - 2] != 0x0f
			|| bytes[image_size - 1] != 0x0b)
		panic("test: self-return guest tail is not UD2");
	uintptr_t expected_rip = INTEGRATION_TEST_CODE_VADDR + image_size - 2;
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		image, image_size, &process, true, NULL, false);
	if(thread_start(thread) != 0) panic("test: self-cap thread_start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	if(status == -EAGAIN) {
		kobject_put(&process->object);
		return -EAGAIN;
	}
	/* vector/address为零区别返回检查拒绝与真正的硬件#PF。 */
	bool return_valid = status == -EFAULT
		&& process->exit_record.reason == ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT
		&& process->exit_record.fault_vector == 0
		&& process->exit_record.fault_address == 0
		&& process->exit_record.fault_instruction_pointer == expected_rip;
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd && !process->quota_account
		&& list_empty(&process->address_space.mappings);
	const char *kind = image == &__ring3_self_unmap_code ? "code" : "stack";
	printk("test: self-return kind=%s return=%u dead=%u rip=%lx\n",
		kind, return_valid, dead_valid, process->exit_record.fault_instruction_pointer);
	kobject_put(&process->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	if(!return_valid || !dead_valid) return -EINVAL;
	printk("test: self-return kind=%s DEAD/page-baseline PASS\n", kind);
	return 0;
}

static int64_t test_self_unmap_reclaim(void) {
	return run_self_return_reclaim(&__ring3_self_unmap_code,
		incbin_sizeof(ring3_self_unmap_code));
}

static int64_t test_self_stack_reclaim(void) {
	return run_self_return_reclaim(&__ring3_self_protect_stack,
		incbin_sizeof(ring3_self_protect_stack));
}

static int64_t test_mapped_cap_exit(void) {
	uint64_t baseline = buddy_allocated_pages();
	memory_object_t *too_large = NULL;
	if(memory_object_create((MEMORY_OBJECT_MAX_PAGES + 1) * MEM_4K,
			&too_large) != 0 || !too_large)
		panic("test: large logical memory object rejected");
	if(memory_object_destroy(too_large) != 0)
		panic("test: large empty memory object destroy failed");
	/* 先保留无检查引用的last-reference路径，再独立观察detach结果。 */
	for(unsigned retain_probe = 0; retain_probe < 2; retain_probe++) {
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
		kobject_t *probe = NULL;
		if(retain_probe) {
			if(capability_lookup(&process->capabilities, handle,
					KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &probe) != 0)
				panic("test: mapped-cap-exit inspection lookup failed");
			memory_object_t *object = container_of(probe, memory_object_t, object);
			irq_flags_t flags = ranked_spinlock_acquire(&object->lock);
			bool prepared = !list_empty(&object->mappings)
				&& atomic_load(&probe->strong_refs, ATOMIC_ACQUIRE) == 3;
			ranked_spinlock_release(&object->lock, flags);
			if(!prepared) panic("test: mapped-cap-exit reference setup failed");
		}
		if(!process_begin_exit(process, 0))
			panic("test: mapped-cap-exit begin failed");
		process_retire(process);
		int finalize_ret = process_finalize_if_quiescent(process);
		if(finalize_ret != 0 && finalize_ret != -EBUSY)
			panic("test: mapped capability prevented finalization");
		process_reap(CAP_TABLE_DEFAULT_QUOTA);
		if(process_state_load(process) != PROCESS_DEAD)
			panic("test: mapped capability finalization did not drain");
		bool detached = address_space_state_load(&process->address_space)
				== ADDRESS_SPACE_DEAD
			&& !process->address_space.pgd
			&& list_empty(&process->address_space.mappings)
			&& !process->quota_account;
		if(probe) {
			memory_object_t *object = container_of(probe, memory_object_t, object);
			irq_flags_t flags = ranked_spinlock_acquire(&object->lock);
			uint32_t retained_refs = atomic_load(&probe->strong_refs, ATOMIC_ACQUIRE);
			bool mappings_empty = list_empty(&object->mappings);
			bool object_idle = !object->committing && !object->active_operations;
			ranked_spinlock_release(&object->lock, flags);
			detached = detached && mappings_empty && object_idle && retained_refs == 1;
			printk("test: mapped-cap-exit observer=1 refs=%u mappings_empty=%u idle=%u detached=%u\n",
				retained_refs, mappings_empty, object_idle, detached);
			/* 最后一个检查引用释放后不再访问object。 */
			kobject_put(probe);
		}
		kobject_put(&process->object);
		if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
		if(!detached) return -EINVAL;
		printk("test: mapped-cap-exit observer=%u DEAD/page-baseline PASS\n", retain_probe);
	}
	return 0;
}

/*
 * MEMORY_CREATE 的配额在 commit 之前记：超额的创建必须在分配物理页之前失败，
 * 而不是"先占内存、映射时才 EDQUOT"（那会让配额挡不住囤内存）。
 */
static int64_t test_create_quota(void) {
	uint64_t baseline = buddy_allocated_pages();
	quota_domain_t *root = NULL;
	quota_domain_t *domain = NULL;
	uint64_t quotas[QUOTA_CATEGORY_COUNT];
	for(size_t category = 0; category < QUOTA_CATEGORY_COUNT; category++)
		quotas[category] = 1024 * 1024;
	quotas[QUOTA_CHILD_DOMAINS] = 1;
	quotas[QUOTA_PROCESSES] = 2;
	quotas[QUOTA_THREADS] = 2;
	quotas[QUOTA_CAP_ENTRIES] = 8;
	quotas[QUOTA_COMMITTED_PAGES] = 2;
	if(quota_domain_create_root(&root) != 0)
		panic("test: create-quota root domain");
	if(quota_domain_create_child(root, quotas, 0x51554f54, &domain) != 0)
		panic("test: create-quota child domain");
	process_t *process = NULL;
	if(process_create_in_domain(domain, 0, &process) != 0)
		panic("test: create-quota process");

	cap_handle_t handle = CAP_HANDLE_INVALID;
	uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE;
	/* 记账点要卡在 create 之前：domain/process 自己的页不参与这条断言。 */
	uint64_t before_create = buddy_allocated_pages();
	int64_t ret = memory_capability_create(process, 3 * MEM_4K, rights, 0,
		&handle);
	if(ret != -EDQUOT)
		panic("test: over-quota create rc=%ld (want -EDQUOT)", (long)ret);
	if(buddy_allocated_pages() != before_create)
		panic("test: over-quota create consumed physical pages");

	uint64_t usage = 0;
	if(quota_account_read(process->quota_account, QUOTA_COMMITTED_PAGES,
			&usage, NULL) != 0 || usage != 0)
		panic("test: rejected create charged usage=%lu", (unsigned long)usage);

	/* 配额之内：创建成功，且记账发生在 create 而不是 map。 */
	if(memory_capability_create(process, 2 * MEM_4K, rights, 0, &handle) != 0)
		panic("test: within-quota create failed");
	if(quota_account_read(process->quota_account, QUOTA_COMMITTED_PAGES,
			&usage, NULL) != 0 || usage != 2)
		panic("test: create did not charge usage=%lu", (unsigned long)usage);
	if(memory_capability_map(process, handle, INTEGRATION_TEST_REMAP_PROBE_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: within-quota map failed");
	if(quota_account_read(process->quota_account, QUOTA_COMMITTED_PAGES,
			&usage, NULL) != 0 || usage != 2)
		panic("test: map double-charged usage=%lu", (unsigned long)usage);

	/* 收尾：关 cap → 对象 release → debit 回到 0。 */
	if(memory_capability_unmap(process, handle) != 0)
		panic("test: create-quota unmap failed");
	if(capability_close(&process->capabilities, handle) != 0)
		panic("test: create-quota close failed");
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	if(quota_account_read(process->quota_account, QUOTA_COMMITTED_PAGES,
			&usage, NULL) != 0 || usage != 0)
		panic("test: release did not debit usage=%lu", (unsigned long)usage);

	if(!process_begin_exit(process, 0))
		panic("test: create-quota begin exit");
	process_retire(process);
	(void)process_finalize_if_quiescent(process);
	process_reap(CAP_TABLE_DEFAULT_QUOTA);
	kobject_put(&process->object);
	kobject_put(&domain->object);
	kobject_put(&root->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	printk("test: create-quota over-quota rejected, create charged, map not double-charged PASS\n");
	return 0;
}

static const integration_test_case_t tests[] = {
	{ "copyout_reclaim", test_copyout_reclaim, 1 },
	{ "sealed_fault_reclaim", test_sealed_fault_reclaim, 1 },
	{ "nx_fault_reclaim", test_nx_fault_reclaim, 1 },
	{ "self_unmap_reclaim", test_self_unmap_reclaim, 1 },
	{ "self_stack_reclaim", test_self_stack_reclaim, 1 },
	{ "mapped_cap_exit", test_mapped_cap_exit, 1 },
	{ "create_quota", test_create_quota, 1 },
};

const integration_test_suite_t integration_test_memory_suite = {
	.name = "memory",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
