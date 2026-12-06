#include <integration/framework.h>
#include <integration/platform.h>

#include <kernel/address_space_mapping.h>
#include <arch/x86_64/kernel/paging.h>
#include <kernel/capability.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/firmware_window.h>
#include <kernel/memory_capability.h>
#include <mm/memory_object.h>
#include <mm/buddy.h>
#include <mm/vmem.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

incbin_extern(ring3_spin);

static volatile uint32_t last_release_reap_armed;
static volatile uint32_t last_release_reap_seen;

void integration_test_address_space_last_release(void) {
	uint32_t expected = 1;
	if(!atomic_compare_exchange_strong(&last_release_reap_armed, &expected, 0,
			ATOMIC_ACQ_REL, ATOMIC_RELAXED))
		return;
	process_reap(CAP_TABLE_DEFAULT_QUOTA);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	atomic_store(&last_release_reap_seen, 1, ATOMIC_RELEASE);
}

static int64_t test_remote_tlb_shootdown(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	memory_object_t *code = NULL;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process, false, &code, false);
	if(thread_start(thread) != 0) panic("test: remote TLB thread_start failed");
	kobject_put(&thread->object);
	uint64_t completed_before = paging_test_remote_shootdowns();
	paging_flush_tlb((pgd_t *)vmem_higher_half(g_kernel_pgd_paddr),
		vmem_higher_half(g_kernel_pgd_paddr));
	if(paging_test_remote_shootdowns() <= completed_before)
		panic("test: kernel TLB probe completed without remote ACK");
	if(memory_object_protect(code, MEMORY_PROT_READ) != 0)
		panic("test: remote TLB protect failed");
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	kobject_put(&code->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	if(status == -EAGAIN) return status;
	if(status != -INTERRUPT_VECTOR_PAGE_FAULT) return -EINVAL;
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_remote_map_operation_gate(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *source;
	process_t *target;
	if(process_create(&source) != 0 || process_create(&target) != 0)
		panic("test: remote map process create failed");
	cap_handle_t handle;
	uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE;
	if(memory_capability_create(source, MEM_4K, rights, 0, &handle) != 0
			|| memory_capability_map_process(source, handle, target,
				INTEGRATION_TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0
			|| atomic_load(&target->address_space.active_refs, ATOMIC_ACQUIRE) != 0)
		panic("test: remote map did not balance address-space operation");
	cap_handle_t retained;
	if(capability_duplicate(&source->capabilities, handle,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, &retained) != 0
			|| capability_close(&source->capabilities, handle) != 0)
		panic("test: remote map authority close prepare failed");
	irq_flags_t target_irq_flags = ranked_spinlock_acquire(
		&target->address_space.page_table_lock);
	int mapping_ret = paging_translate(target->address_space.pgd,
		INTEGRATION_TEST_REMAP_PROBE_VADDR, &(uintptr_t){0});
	ranked_spinlock_release(&target->address_space.page_table_lock,
		target_irq_flags);
	if(mapping_ret != 0)
		panic("test: source close revoked committed remote mapping");
	if(!process_begin_exit(target, 0)
			|| memory_capability_map_process(source, retained, target,
				INTEGRATION_TEST_REMAP_PROBE_VADDR + MEM_4K,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != -EPERM
			|| atomic_load(&target->address_space.active_refs, ATOMIC_ACQUIRE) != 0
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
				INTEGRATION_TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: protect rollback prepare failed");
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&process->address_space.page_table_lock);
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	if(paging_unmap_unlocked(process->address_space.pgd,
			INTEGRATION_TEST_REMAP_PROBE_VADDR + MEM_4K, &reclaim) != 0) {
		ranked_spinlock_release(&process->address_space.page_table_lock, irq_flags);
		panic("test: protect rollback fault injection failed");
	}
	ranked_spinlock_release(&process->address_space.page_table_lock, irq_flags);
	paging_flush_tlb(process->address_space.pgd,
		INTEGRATION_TEST_REMAP_PROBE_VADDR + MEM_4K);
	paging_reclaim_batch_release(&reclaim);
	if(memory_object_protect_in(object, &process->address_space,
			MEMORY_PROT_READ) != -ENOENT
			|| !address_space_user_access_ok(&process->address_space,
				INTEGRATION_TEST_REMAP_PROBE_VADDR, USER_ACCESS_WRITE))
		panic("test: protect rollback did not restore prior permissions");
	irq_flags = ranked_spinlock_acquire(&process->address_space.page_table_lock);
	int ret = paging_map_noreplace_unlocked(process->address_space.pgd,
		INTEGRATION_TEST_REMAP_PROBE_VADDR + MEM_4K,
		pmem_paddr_from_page(memory_object_page_at(object, 1)), PAGE_RW | PAGE_US | PAGE_NX);
	ranked_spinlock_release(&process->address_space.page_table_lock, irq_flags);
	if(ret != 0) panic("test: protect rollback mapping repair failed");
	paging_flush_tlb(process->address_space.pgd,
		INTEGRATION_TEST_REMAP_PROBE_VADDR + MEM_4K);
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
	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	object->active_operations++;
	ranked_spinlock_release(&object->lock, irq_flags);
	if(memory_object_destroy(object) != -EBUSY
			|| atomic_load(&object->object.lifecycle, ATOMIC_ACQUIRE) != KOBJECT_LIVE)
		panic("test: destroy crossed active memory operation");
	irq_flags = ranked_spinlock_acquire(&object->lock);
	object->active_operations--;
	ranked_spinlock_release(&object->lock, irq_flags);
	if(memory_object_commit(object) != 0 || memory_object_destroy(object) != 0)
		panic("test: memory object did not close after operation drain");
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	if(memory_object_create(MEM_4K, &object) != 0
			|| kobject_begin_close(&object->object) != 0
			|| memory_object_commit(object) != -EOBJCLOSED
			|| memory_object_seal_range(object, 0, MEM_4K,
				MEMORY_SEAL_NO_WRITE) != -EOBJCLOSED)
		panic("test: closing memory object accepted a new operation");
	kobject_put(&object->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_address_space_last_release_handoff(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	if(process_create(&process) != 0
			|| !address_space_try_reserve_operation(&process->address_space)
			|| !process_begin_exit(process, 0))
		panic("test: last-release handoff prepare failed");
	kobject_put(&process->object);
	/* Move the zero-ref allocation through kobject release into the process
	 * reaper, then force one busy pass while the active ref remains held. */
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	process_reap(1);
	atomic_store(&last_release_reap_seen, 0, ATOMIC_RELAXED);
	atomic_store(&last_release_reap_armed, 1, ATOMIC_RELEASE);
	address_space_release_active(&process->address_space);
	if(atomic_load(&last_release_reap_seen, ATOMIC_ACQUIRE) != 1)
		panic("test: last-release handoff hook was not reached");
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_cooperative_tlb_service(void) {
	uint64_t before = paging_test_cooperative_services();
	paging_test_service_local_request();
	return paging_test_cooperative_services() == before + 1 ? 0 : -EIO;
}

static int64_t test_sparse_page_table_reclaim(void) {
	static const uintptr_t addresses[] = {
		UINT64_C(0x0000000000400000),
		UINT64_C(0x0000000040400000),
		UINT64_C(0x0000008000400000),
	};
	uint64_t baseline = buddy_allocated_pages();
	pgd_t *pgd = paging_create_pgd();
	page_t *data = buddy_alloc(ZONE_NORMAL, 0);
	if(!pgd || !data) panic("test: sparse paging allocation failed");
	uint64_t retained = buddy_allocated_pages();
	for(size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); i++)
		if(paging_map_noreplace(pgd, addresses[i], pmem_paddr_from_page(data),
				PAGE_US | PAGE_RW | PAGE_NX) != 0)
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

static int64_t test_2m_leaf_map_unmap(void) {
	uint64_t baseline = buddy_allocated_pages();
	pgd_t *pgd = paging_create_pgd();
	if(!pgd) return -ENOMEM;
	page_t *data = buddy_alloc(ZONE_NORMAL, 9);
	if(!data) {
		paging_destroy_user_root(pgd);
		return -ENOMEM;
	}
	uintptr_t vaddr = 0x40000000ULL;
	uintptr_t paddr = pmem_paddr_from_page(data);
	uintptr_t translated = 0;
	page_entry_t flags = PAGE_US | PAGE_RW | PAGE_NX;

	if(paging_map_2m_noreplace(pgd, vaddr, paddr, flags) != 0
			|| paging_translate(pgd, vaddr + 0x1234, &translated) != 0
			|| translated != paddr + 0x1234
			|| paging_map_2m_noreplace(pgd, vaddr, paddr, flags) != -EEXIST)
		panic("test: 2m leaf map/translate failed");
	/*
	 * 访问判据必须认得大页叶子：paging_lookup_pte() 在叶子上返回 NULL，
	 * 用它判"可访问"会把合法映射判成不存在（THREAD_CREATE 因此返回 -EFAULT）。
	 */
	page_entry_t leaf = 0;
	if(!paging_user_effective_flags(pgd, vaddr + 0x1234, &leaf)
			|| !(leaf & PAGE_PS) || !(leaf & PAGE_US)
			|| !paging_user_is_accessible(pgd, vaddr + 0x1234,
					USER_ACCESS_WRITE)
			|| paging_user_is_accessible(pgd, vaddr + 0x1234,
					USER_ACCESS_EXECUTE)
			|| !paging_user_stack_check_range(pgd, vaddr, 2 * MEM_4K))
		panic("test: 2m leaf 未被访问判据认出来");
	if(paging_unmap_2m(pgd, vaddr) != 0
			|| paging_translate(pgd, vaddr, &translated) == 0)
		panic("test: 2m leaf unmap failed");

	if(paging_map_2m_noreplace(pgd, vaddr, paddr, flags) != 0)
		panic("test: 2m leaf remap failed");
	/* Partial protect 必须 split 2 MiB leaf，而不是返回 -ENOENT。 */
	if(paging_protect_unlocked(pgd, vaddr + MEM_4K, PAGE_US | PAGE_NX) != 0
			|| paging_translate(pgd, vaddr + MEM_4K, &translated) != 0)
		panic("test: 2m partial protect failed");
	if(paging_unmap(pgd, vaddr + MEM_4K) != 0
			|| paging_translate(pgd, vaddr + 2 * MEM_4K, &translated) != 0
			|| translated != paddr + 2 * MEM_4K)
		panic("test: 2m partial unmap failed");

	/* memory_object 的 2 MiB extent 必须能落到 PMD leaf。 */
	memory_object_t *object = NULL;
	if(memory_object_create(MEM_2M, &object) != 0
			|| memory_object_commit(object) != 0)
		panic("test: 2m memory object commit failed");
	page_t *object_page = memory_object_page_at(object, 0);
	int map_ret = object_page ? paging_map_2m_noreplace(pgd, 0x40400000ULL,
		pmem_paddr_from_page(object_page), flags) : -EINVAL;
	int tr_ret = paging_translate(pgd, 0x40400000ULL + 0x1000, &translated);
	if(!object_page || (pmem_paddr_from_page(object_page) & MEM_2MMASK)
			|| map_ret != 0 || tr_ret != 0
			|| translated != pmem_paddr_from_page(object_page) + 0x1000) {
		printk("test: mo2m page=%p pa=%lx map=%d tr=%d got=%lx want=%lx\n",
			object_page, object_page ? pmem_paddr_from_page(object_page) : 0,
			map_ret, tr_ret, translated,
			object_page ? pmem_paddr_from_page(object_page) + 0x1000 : 0);
		panic("test: memory_object 2m mapping failed");
	}
	if(paging_unmap_2m(pgd, 0x40400000ULL) != 0
			|| memory_object_destroy(object) != 0)
		panic("test: memory_object 2m teardown failed");
	kobject_reap(128);

	paging_destroy_user_root(pgd);
	buddy_free(data);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_large_page_translate(void) {
	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	uintptr_t offset = 0x1234;
	uintptr_t translated;
	uint64_t baseline = buddy_allocated_pages();
	if(paging_translate(kernel_pgd, vmem_higher_half(MEM_2M) + offset,
			&translated) != 0 || translated != MEM_2M + offset)
		return -EFAULT;
	if(paging_map_noreplace(kernel_pgd, vmem_higher_half(MEM_2M), MEM_4K,
			PAGE_RW | PAGE_NX) != -EEXIST
			|| buddy_allocated_pages() != baseline)
		return -ENOMEM;
	return 0;
}

static int64_t test_firmware_window_map(void) {
	uint64_t baseline = buddy_allocated_pages();
	firmware_window_t *window = NULL;
	if(firmware_window_create_from_ledger(&window) != 0)
		panic("test: firmware window ledger unavailable");
	if(firmware_window_region_count(window) == 0)
		panic("test: firmware window has no regions");
	const firmware_memory_region_t *region = firmware_window_region_at(window, 0);
	process_t *process;
	if(process_create(&process) != 0)
		panic("test: firmware window process create failed");
	const uintptr_t vaddr = 0x50000000ULL;
	cap_handle_t window_handle = CAP_HANDLE_INVALID;
	if(capability_install(&process->capabilities, &window->object,
			ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_MASK,
			CAP_ENTRY_REVOCABLE, &window_handle) != 0)
		panic("test: firmware window capability install failed");
	int ret = firmware_window_map_syscall(process, window_handle, 0, 0,
		MEM_4K, vaddr, 0);
	if(ret != 0)
		panic("test: firmware window map syscall failed ret=%d", ret);
	uintptr_t translated = 0;
	if(paging_translate(process->address_space.pgd, vaddr, &translated) != 0
			|| translated != region->physical_start)
		panic("test: firmware window translation mismatch");
	if(firmware_window_map_syscall(process, window_handle, 0, 0,
			MEM_4K, vaddr, 0) != -EEXIST)
		panic("test: firmware window duplicate map accepted");
	if(firmware_window_unmap_syscall(process, window_handle, vaddr,
			MEM_4K) != 0
			|| paging_translate(process->address_space.pgd, vaddr,
				&translated) == 0)
		panic("test: firmware window unmap syscall failed");
	if(capability_close(&process->capabilities, window_handle) != 0)
		panic("test: firmware window capability close failed");
	if(kobject_begin_close(&window->object) != 0)
		panic("test: firmware window close failed");
	kobject_put(&window->object);
	if(!process_begin_exit(process, 0)
			|| process_finalize_if_quiescent(process) != 0)
		panic("test: firmware window process exit failed");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "remote_tlb", test_remote_tlb_shootdown, 2 },
	{ "cooperative_tlb", test_cooperative_tlb_service, 1 },
	{ "remote_map_gate", test_remote_map_operation_gate, 1 },
	{ "protect_rollback", test_memory_protect_rollback, 1 },
	{ "memory_op_gate", test_memory_object_operation_gate, 1 },
	{ "as_last_release", test_address_space_last_release_handoff, 1 },
	{ "sparse_pt_reclaim", test_sparse_page_table_reclaim, 1 },
	{ "pt_alloc_rollback", test_page_table_allocation_rollback, 1 },
	{ "large_pt_translate", test_large_page_translate, 1 },
	{ "2m_leaf_map_unmap", test_2m_leaf_map_unmap, 1 },
	{ "firmware_window_map", test_firmware_window_map, 1 },
};

const integration_test_suite_t integration_test_address_space_suite = {
	.name = "address_space",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
