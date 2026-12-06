/*
 * x86_64 页表操作实现
 *
 * 职责: 多级页表遍历、页映射/取消映射/权限修改、大页拆分（1 GiB / 2 MiB）、
 *       TLB shootdown（通过 IPI 通知其他 CPU 清除旧地址转换缓存）、
 *       内核栈分配（guarded arena）
 *
 * generation 机制: 每次 shootdown 递增全局 generation,
 *     目标 CPU 回应其 ack_generation发送方等待所有目标 ack 到齐再释放 mailbox
 *     避免将较早批次的 ack 误认为当前批次的确认
 *
 * 详见 doc/learning/virtual-memory.md
 */
#include "kernel/paging.h"
#include "base.h"
#include <kernel/apic.h>
#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/intr.h>
#include <kernel/io.h>
#include <kernel/paging.h>

#include <mm/buddy.h>
#include <mm/vmem.h>

#include <stdint.h>
#include <utils/lock.h>
#include <kernel/panic.h>
#include <utils/memutils.h>
#include <utils/atomic.h>

uintptr_t g_kernel_pgd_paddr = 0;
static irq_spinlock_t paging_lock = {0};
static raw_spinlock_t tlb_shootdown_lock = {0};
static irq_spinlock_t kernel_stack_lock = {0};
static uint64_t guarded_stack_bitmap[GUARDED_STACK_ARENA_SLOTS / 64];

/* 只标识 mailbox request/ACK；不表示 address-space coherence 或缺代。 */
static uint64_t tlb_generation;

#define PAGE_4K_CALLER_FLAGS \
	(PAGE_RW | PAGE_US | PAGE_WT | PAGE_CD | PAGE_AC | PAGE_NX)

#ifdef QEMU_INTEGRATION_TEST
static volatile int32_t paging_test_allocations_before_failure = -1;
static volatile uint64_t paging_test_selected_remote_targets;
static volatile uint64_t paging_test_completed_remote_shootdowns;
static volatile uint64_t paging_test_cooperative_service_count;

void paging_test_fail_page_table_alloc_after(int32_t successful_allocations) {
	atomic_store(&paging_test_allocations_before_failure,
		successful_allocations, ATOMIC_RELEASE);
}

static bool paging_test_fail_page_table_alloc(void) {
	int32_t remaining = atomic_load(
		&paging_test_allocations_before_failure, ATOMIC_ACQUIRE);
	if(remaining < 0) return false;
	if(remaining == 0) {
		atomic_store(&paging_test_allocations_before_failure, -1,
			ATOMIC_RELEASE);
		return true;
	}
	atomic_sub_fetch(&paging_test_allocations_before_failure, 1,
		ATOMIC_ACQ_REL);
	return false;
}

uint64_t paging_test_remote_shootdowns(void) {
	return atomic_load(&paging_test_completed_remote_shootdowns,
		ATOMIC_ACQUIRE);
}

uint64_t paging_test_remote_targets(void) {
	return atomic_load(&paging_test_selected_remote_targets, ATOMIC_ACQUIRE);
}

uint64_t paging_test_cooperative_services(void) {
	return atomic_load(&paging_test_cooperative_service_count, ATOMIC_ACQUIRE);
}

void paging_test_service_local_request(void) {
	uint32_t expected = 0;
	if(!atomic_compare_exchange_strong(&per_cpu->tlb_request_busy, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED))
		panic("paging: local service probe found busy mailbox");
	uint64_t generation = atomic_add_fetch(&tlb_generation, 1, ATOMIC_RELAXED);
	per_cpu->tlb_request_pgd_paddr = 0;
	per_cpu->tlb_request_vaddr = 0;
	atomic_store(&per_cpu->tlb_request_generation, generation, ATOMIC_RELEASE);
	paging_service_pending_tlb();
	if(atomic_load(&per_cpu->tlb_ack_generation, ATOMIC_ACQUIRE) < generation)
		panic("paging: local service probe did not ACK generation=%lu", generation);
	atomic_store(&per_cpu->tlb_request_busy, 0, ATOMIC_RELEASE);
}
#endif

extern char _text[];
extern char _etext[];
static int split_2mb_page(pmd_t *pmd_e, uintptr_t vaddr,
	page_t **out_page);

static bool direct_map_range_executable(uintptr_t paddr, size_t size,
	uintptr_t text_begin, uintptr_t text_end) {
	return (text_begin < paddr + size && text_end > paddr)
		|| (AP_BOOTSTRAP_PADDR < paddr + size
			&& AP_BOOTSTRAP_PADDR + MEM_4K > paddr);
}

static pte_t *paging_direct_map_pte(uintptr_t paddr) {
	uintptr_t vaddr = vmem_higher_half(paddr);
	pgd_t *pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);
	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
	if(!(*pmd_e & PAGE_P) || (*pmd_e & PAGE_PS)) return NULL;
	pte_t *pte = paging_pmde_to_pte(pmd_e);
	return paging_pte_offset(pte, vaddr);
}

#define TLB_WAIT_TIMEOUT TIME_1S
#define TLB_WAIT_FALLBACK_SPINS 100000000U

static bool paging_tlb_wait_expired(uint64_t start, uint32_t *spins) {
	uint64_t now = clocksource_ns();
	if(start != 0 && now - start >= TLB_WAIT_TIMEOUT) return true;
	if(*spins == 0) return true;
	--*spins;
	return false;
}

static void paging_tlb_wait_failed(const char *reason, cpu_t *cpu,
	uint64_t generation) {
	panic("paging: TLB wait stalled reason=%s target=%u generation=%lu "
		"request=%lu ack=%lu as_state=%u active_as=%p pgd=%lx "
		"switch=%lu sched_stage=%u intr={vector=%u depth=%u} lock_depth=%u",
		reason,
		cpu ? cpu->apic_id : UINT32_MAX,
		generation,
		cpu ? atomic_load(&cpu->tlb_request_generation, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->tlb_ack_generation, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->address_space_state, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->active_address_space, ATOMIC_ACQUIRE) : NULL,
		cpu ? atomic_load(&cpu->active_pgd_paddr, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->switch_generation, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->sched_transition_stage, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->interrupt_dispatch_vector, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->interrupt_dispatch_depth, ATOMIC_ACQUIRE) : 0,
		cpu ? atomic_load(&cpu->lockdep_depth, ATOMIC_ACQUIRE) : 0);
}

static void paging_tlb_service_local_request(void) {
	uint64_t generation = atomic_load(
		&per_cpu->tlb_request_generation, ATOMIC_ACQUIRE);
	if(generation <= atomic_load(&per_cpu->tlb_ack_generation,
			ATOMIC_RELAXED))
		return;

	uintptr_t pgd_paddr = per_cpu->tlb_request_pgd_paddr;
	uintptr_t vaddr = per_cpu->tlb_request_vaddr;
	cpu_t *current_cpu = (cpu_t *)per_cpu;
	uint64_t switch_generation = atomic_load(&current_cpu->switch_generation,
		ATOMIC_ACQUIRE);
	bool switching = (switch_generation & 1) != 0;
	cpu_address_space_snapshot_t snapshot = { .state = CPU_AS_SWITCHING };
	if(!switching) {
		snapshot = cpu_address_space_snapshot_load(current_cpu);
		assert(cpu_address_space_snapshot_valid(&snapshot));
	}
	/* An IPI may interrupt this CPU's odd-generation CR3 commit; never wait on self. */
	if(pgd_paddr == 0 || switching || snapshot.state == CPU_AS_SWITCHING
			|| (snapshot.state == CPU_AS_USER
				&& snapshot.active_pgd_paddr == pgd_paddr))
		paging_invlpg(vaddr);
	atomic_store(&per_cpu->tlb_ack_generation, generation, ATOMIC_RELEASE);
}

void paging_service_pending_tlb(void) {
#ifdef QEMU_INTEGRATION_TEST
	atomic_fetch_add(&paging_test_cooperative_service_count, 1, ATOMIC_RELEASE);
#endif
	paging_tlb_service_local_request();
}

void paging_cache_type_init(void) {
	uint64_t original_pat = io_rdmsr(MSR_IA32_PAT);
	if(original_pat != X86_PAT_STANDARD)
		panic("paging: firmware PAT layout is unsupported: 0x%llx",
			(unsigned long long)original_pat);
}

static struct intr_regs_frame *paging_tlb_shootdown_handler(
	struct intr_regs_frame *frame, void *data
) {
	(void)data;
	paging_tlb_service_local_request();
	return frame;
}

static bool paging_tlb_cpu_may_use_pgd(cpu_t *cpu, uintptr_t pgd_paddr) {
	if(pgd_paddr == 0) return true;
	uint64_t generation_before = atomic_load(&cpu->switch_generation,
		ATOMIC_ACQUIRE);
	if(generation_before & 1) return true;
	uint32_t state = atomic_load(&cpu->address_space_state, ATOMIC_ACQUIRE);
	uintptr_t active_pgd = atomic_load(&cpu->active_pgd_paddr,
		ATOMIC_ACQUIRE);
	uint64_t generation_after = atomic_load(&cpu->switch_generation,
		ATOMIC_ACQUIRE);
	if(generation_before != generation_after || (generation_after & 1))
		return true;
	return state == CPU_AS_SWITCHING
		|| (state == CPU_AS_USER && active_pgd == pgd_paddr);
}

void paging_init_smp(void) {
	tlb_generation = 0;
	if(intr_register_handler(INTERRUPT_VECTOR_TLB_SHOOTDOWN,
			paging_tlb_shootdown_handler, NULL) != 0)
		panic("paging: failed to register TLB shootdown vector");
}

static void paging_tlb_shootdown_paddr(uintptr_t pgd_paddr, uintptr_t vaddr) {
#ifndef ZERO_HOST_TEST
	irq_flags_t irq_flags;
	asm volatile("pushfq; popq %0; cli" : "=r"(irq_flags) :: "memory");
#endif
	while(!raw_spinlock_try_acquire(&tlb_shootdown_lock)) {
		/* A current sender may be waiting for this CPU's mailbox ACK. */
		paging_tlb_service_local_request();
		asm volatile("pause");
	}
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		uint64_t cpu_flags = atomic_load(&cpu->flags, ATOMIC_ACQUIRE);
		if(cpu->apic_id == per_cpu->apic_id || !(cpu_flags & CPU_STARTED)
				|| !paging_tlb_cpu_may_use_pgd(cpu, pgd_paddr))
			continue;

		uint32_t expected = 0;
		uint32_t spins = TLB_WAIT_FALLBACK_SPINS;
		uint64_t wait_start = clocksource_ns();
		while(!atomic_compare_exchange_weak(&cpu->tlb_request_busy, &expected, 1,
				ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
			if(paging_tlb_wait_expired(wait_start, &spins))
				paging_tlb_wait_failed("mailbox", cpu, 0);
			expected = 0;
			paging_tlb_service_local_request();
			__asm__ volatile("pause");
		}

		uint64_t generation = atomic_add_fetch(
			&tlb_generation, 1, ATOMIC_RELAXED);
		cpu->tlb_request_pgd_paddr = pgd_paddr;
		cpu->tlb_request_vaddr = vaddr;
		atomic_store(&cpu->tlb_request_generation,
			generation, ATOMIC_RELEASE);
#ifdef QEMU_INTEGRATION_TEST
		atomic_fetch_add(&paging_test_selected_remote_targets, 1,
			ATOMIC_RELEASE);
#endif
		apic_ipi_send(cpu->apic_id, IPI_FIXED,
			INTERRUPT_VECTOR_TLB_SHOOTDOWN);
		spins = TLB_WAIT_FALLBACK_SPINS;
		wait_start = clocksource_ns();
		while(atomic_load(&cpu->tlb_ack_generation, ATOMIC_ACQUIRE)
				< generation) {
			if(paging_tlb_wait_expired(wait_start, &spins))
				paging_tlb_wait_failed("ack", cpu, generation);
			paging_tlb_service_local_request();
			__asm__ volatile("pause");
		}
#ifdef QEMU_INTEGRATION_TEST
		atomic_fetch_add(&paging_test_completed_remote_shootdowns, 1,
			ATOMIC_RELEASE);
#endif
		atomic_store(&cpu->tlb_request_busy, 0, ATOMIC_RELEASE);
	}
	raw_spinlock_release(&tlb_shootdown_lock);
#ifndef ZERO_HOST_TEST
	asm volatile("pushq %0; popfq" : : "r"(irq_flags) : "memory");
#endif
}

static void paging_tlb_shootdown(pgd_t *pgd, uintptr_t vaddr) {
	paging_tlb_shootdown_paddr(vmem_strip_mask((uintptr_t)pgd), vaddr);
}

static void paging_tlb_shootdown_kernel(uintptr_t vaddr) {
	paging_tlb_shootdown_paddr(0, vaddr);
}

void paging_direct_map_finalize_nx(void) {
	pgd_t *pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	uintptr_t text_begin = vmem_strip_mask((uintptr_t)_text);
	uintptr_t text_end = vmem_strip_mask((uintptr_t)_etext);
	for(uintptr_t paddr = 0; paddr < g_direct_map_phys_limit;
			paddr += MEM_2M) {
		uintptr_t vaddr = vmem_higher_half(paddr);
		pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
		p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
		p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
		pud_t *pud = paging_p4de_to_pud(p4d_e);
		pud_t *pud_e = paging_pud_offset(pud, vaddr);
		if(!(*pud_e & PAGE_P)) continue;
		pmd_t *pmd = paging_pude_to_pmd(pud_e);
		pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
		if(!(*pmd_e & PAGE_P)) continue;
		if(*pmd_e & PAGE_PS) {
			if(paddr == 0) {
				if(split_2mb_page(pmd_e, vaddr, NULL) != 0)
					panic("paging: failed to split AP bootstrap direct-map leaf");
			} else if(direct_map_range_executable(paddr, MEM_2M,
					text_begin, text_end)) {
				if(split_2mb_page(pmd_e, vaddr, NULL) != 0)
					panic("paging: failed to split executable direct-map leaf");
			} else {
				*pmd_e |= PAGE_NX;
				continue;
			}
		}
		pte_t *pte = paging_pmde_to_pte(pmd_e);
		for(size_t i = 0; i < PAGE_TABLE_ENTRIES; i++) {
			if(!(pte[i] & PAGE_P)) continue;
			uintptr_t page_paddr = paddr + i * MEM_4K;
			bool kernel_text = text_begin < page_paddr + MEM_4K
				&& text_end > page_paddr;
			bool ap_bootstrap = AP_BOOTSTRAP_PADDR < page_paddr + MEM_4K
				&& AP_BOOTSTRAP_PADDR + MEM_4K > page_paddr;
			if(kernel_text)
				pte[i] &= ~(PAGE_RW | PAGE_NX);
			else if(ap_bootstrap)
				pte[i] &= ~PAGE_NX;
			else
				pte[i] |= PAGE_NX;
		}
	}
	for(uintptr_t paddr = text_begin & ~MEM_4KMASK;
			paddr < text_end; paddr += MEM_4K) {
		pte_t *pte = paging_direct_map_pte(paddr);
		if(!pte || !(*pte & PAGE_P) || (*pte & PAGE_RW) || (*pte & PAGE_NX))
			panic("paging: kernel text is not RX at paddr=0x%lx", paddr);
	}
	uintptr_t cr3;
	asm volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) : : "memory");
}

void paging_ap_bootstrap_prepare_rwx(void) {
	pte_t *pte = paging_direct_map_pte(AP_BOOTSTRAP_PADDR);
	if(!pte || !(*pte & PAGE_P))
		panic("paging: missing AP bootstrap mapping");
	*pte = (*pte | PAGE_RW) & ~PAGE_NX;
	paging_invlpg(AP_BOOTSTRAP_PADDR);
	paging_invlpg(vmem_higher_half(AP_BOOTSTRAP_PADDR));
	if(!(*pte & PAGE_RW) || (*pte & PAGE_NX))
		panic("paging: AP bootstrap mapping is not RWX");
}

void paging_ap_bootstrap_finalize_rx(void) {
	pte_t *pte = paging_direct_map_pte(AP_BOOTSTRAP_PADDR);
	if(!pte || !(*pte & PAGE_P))
		panic("paging: missing AP bootstrap mapping");
	*pte &= ~(PAGE_RW | PAGE_NX);
	paging_invlpg(AP_BOOTSTRAP_PADDR);
	paging_invlpg(vmem_higher_half(AP_BOOTSTRAP_PADDR));
	paging_tlb_shootdown_kernel(AP_BOOTSTRAP_PADDR);
	paging_tlb_shootdown_kernel(vmem_higher_half(AP_BOOTSTRAP_PADDR));
	if((*pte & PAGE_RW) || (*pte & PAGE_NX))
		panic("paging: AP bootstrap mapping is not RX");
}

pgd_t *paging_create_pgd(void) {
	page_t *page = buddy_alloc(ZONE_NORMAL, 0);
	if(!page) return NULL;
	page->flags |= PG_PAGETABLE;
	uintptr_t va = vmem_higher_half_from_page(page);
	pgd_t *new_pgd = (pgd_t *)va;
	memset(new_pgd, 0, MEM_4K);

	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);

	for(int i = PAGE_TABLE_KERNEL_HALF_INDEX; i < PAGE_TABLE_ENTRIES; i++)
		new_pgd[i] = kernel_pgd[i];

	return new_pgd;
}

static page_t *alloc_page_table(void) {
#ifdef QEMU_INTEGRATION_TEST
	if(paging_test_fail_page_table_alloc()) return NULL;
#endif
	page_t *page = buddy_alloc(ZONE_NORMAL, 0);
	if(!page) return NULL;
	uintptr_t va = vmem_higher_half_from_page(page);
	memset((void *)va, 0, MEM_4K);
	page->flags |= PG_PAGETABLE;
	return page;
}

static int split_2mb_page(pmd_t *pmd_e, uintptr_t vaddr,
	page_t **out_page) {
	uintptr_t pmd_val = *pmd_e;
	uintptr_t base_phys = pmd_val & ~(MEM_4KMASK | PAGE_NX);
	base_phys &= ~((1ULL << 21) - 1);

	page_t *pte_page = alloc_page_table();
	if(!pte_page) return -ENOMEM;
	uintptr_t pte_phys = pmem_paddr_from_page(pte_page);
	pte_t *pte = (pte_t *)vmem_higher_half(pte_phys);

	uintptr_t flags = pmd_val & (PAGE_P | PAGE_RW | PAGE_US | PAGE_WT | PAGE_CD | PAGE_NX);
	for(int j = 0; j < 512; j++)
		pte[j] = (base_phys + ((uintptr_t)j << 12)) | flags;

	*pmd_e = pte_phys | PAGE_P | PAGE_RW | (pmd_val & PAGE_US);
	if(out_page) *out_page = pte_page;

	paging_invlpg(vaddr);
	return 0;
}

/*
 * 1 GiB leaf 拆到目标 4 KiB leaf 需要两页。两页都在私有状态准备完成后才
 * 发布 PUD entry，避免第二次分配失败时留下已经可见的半拆分页表。
 */
static pte_t *split_1gb_page_to_pte(pud_t *pud_e, uintptr_t vaddr) {
	uintptr_t pud_val = *pud_e;
	uintptr_t base_phys = pud_val & ~(MEM_4KMASK | PAGE_NX);
	base_phys &= ~((1ULL << 30) - 1);

	page_t *pmd_page = alloc_page_table();
	if(!pmd_page) return NULL;
	uintptr_t pmd_phys = pmem_paddr_from_page(pmd_page);
	pmd_t *pmd = (pmd_t *)vmem_higher_half(pmd_phys);

	uintptr_t flags = (pud_val & (PAGE_P | PAGE_RW | PAGE_US | PAGE_WT | PAGE_CD | PAGE_NX)) | PAGE_PS;
	for(int j = 0; j < 512; j++)
		pmd[j] = (base_phys + ((uintptr_t)j << 21)) | flags;

	pmd_t *target_pmd = paging_pmd_offset(pmd, vaddr);
	page_t *pte_page = alloc_page_table();
	if(!pte_page) {
		pmd_page->flags &= ~PG_PAGETABLE;
		buddy_free(pmd_page);
		return NULL;
	}
	uintptr_t pte_phys = pmem_paddr_from_page(pte_page);
	pte_t *pte = (pte_t *)vmem_higher_half(pte_phys);
	uintptr_t target_base = paging_leaf_base(*target_pmd, 21);
	uintptr_t pte_flags = *target_pmd
		& (PAGE_P | PAGE_RW | PAGE_US | PAGE_WT | PAGE_CD | PAGE_NX);
	for(int j = 0; j < 512; j++)
		pte[j] = (target_base + ((uintptr_t)j << 12)) | pte_flags;
	*target_pmd = pte_phys | PAGE_P | PAGE_RW | (pud_val & PAGE_US);

	*pud_e = pmd_phys | PAGE_P | PAGE_RW | (pud_val & PAGE_US);
	return paging_pte_offset(pte, vaddr);
}

/*
 * 从首个缺失层级开始，先在未发布的私有页中构造完整子树，最后只发布顶层 entry。
 * 这样 allocator 失败时可直接释放私有页，不会让其他 CPU 观察到随后被回收的页表页。
 * child_level: 4=P4D, 3=PUD, 2=PMD, 1=PTE。
 */
static pte_t *paging_install_missing_path(page_entry_t *parent_entry,
	int child_level, uintptr_t vaddr, page_entry_t table_flags) {
	if(*parent_entry & PAGE_P || child_level < 1 || child_level > 4)
		panic("paging: invalid missing path level=%d entry=%lx",
			child_level, *parent_entry);

	page_t *pages[4] = {0};
	page_entry_t *tables[4] = {0};
	for(int i = 0; i < child_level; i++) {
		pages[i] = alloc_page_table();
		if(!pages[i]) {
			while(i > 0) {
				page_t *page = pages[--i];
				page->flags &= ~PG_PAGETABLE;
				buddy_free(page);
			}
			return NULL;
		}
		tables[i] = (page_entry_t *)vmem_higher_half_from_page(pages[i]);
	}

	for(int i = 0; i + 1 < child_level; i++) {
		int level = child_level - i;
		page_entry_t *entry;
		switch(level) {
		case 4:
			entry = paging_p4d_offset((p4d_t *)tables[i], vaddr);
			break;
		case 3:
			entry = paging_pud_offset((pud_t *)tables[i], vaddr);
			break;
		case 2:
			entry = paging_pmd_offset((pmd_t *)tables[i], vaddr);
			break;
		default:
			panic("paging: invalid private path level=%d", level);
		}
		*entry = pmem_paddr_from_page(pages[i + 1]) | table_flags;
	}

	*parent_entry = pmem_paddr_from_page(pages[0]) | table_flags;
	return paging_pte_offset((pte_t *)tables[child_level - 1], vaddr);
}

static pte_t *paging_walk_pte_domain(pgd_t *pgd, uintptr_t vaddr,
	bool alloc, bool user) {
	page_entry_t table_flags = PAGE_P | PAGE_RW | (user ? PAGE_US : 0);
	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);

	if(!(*p4d_e & PAGE_P)) {
		if(!alloc) return NULL;
		return paging_install_missing_path(p4d_e, 3, vaddr, table_flags);
	}

	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);

	if(!(*pud_e & PAGE_P)) {
		if(!alloc) return NULL;
		return paging_install_missing_path(pud_e, 2, vaddr, table_flags);
	} else if(*pud_e & PAGE_PS) {
		if(!alloc) return NULL;
		return split_1gb_page_to_pte(pud_e, vaddr);
	}

	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);

	if(!(*pmd_e & PAGE_P)) {
		if(!alloc) return NULL;
		return paging_install_missing_path(pmd_e, 1, vaddr, table_flags);
	} else if(*pmd_e & PAGE_PS) {
		if(!alloc) return NULL;
		if(split_2mb_page(pmd_e, vaddr, NULL) != 0) return NULL;
	}

	pte_t *pte = paging_pmde_to_pte(pmd_e);

	return paging_pte_offset(pte, vaddr);
}

static pte_t *paging_ensure_pte(pgd_t *pgd, uintptr_t vaddr) {
	return paging_walk_pte_domain(pgd, vaddr, true,
		vaddr < USER_CANONICAL_TOP);
}

/*
 * 确保 PMD table 存在但不分配 PTE table。2 MiB leaf 直接写 PMD entry；
 * 已有的 4 KiB/1 GiB 映射不在这里拆分，由 caller 返回 -EEXIST。
 */
static int paging_ensure_pmd_table(pgd_t *pgd, uintptr_t vaddr,
		pmd_t **out_table, pmd_t **out_entry) {
	page_entry_t table_flags = PAGE_P | PAGE_RW
		| (vaddr < USER_CANONICAL_TOP ? PAGE_US : 0);
	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);

	if(!(*p4d_e & PAGE_P)) {
		page_t *pud_page = alloc_page_table();
		if(!pud_page) return -ENOMEM;
		page_t *pmd_page = alloc_page_table();
		if(!pmd_page) {
			pud_page->flags &= ~PG_PAGETABLE;
			buddy_free(pud_page);
			return -ENOMEM;
		}
		pud_t *pud = (pud_t *)vmem_higher_half_from_page(pud_page);
		pmd_t *pmd = (pmd_t *)vmem_higher_half_from_page(pmd_page);
		*paging_pud_offset(pud, vaddr) = pmem_paddr_from_page(pmd_page)
			| table_flags;
		*p4d_e = pmem_paddr_from_page(pud_page) | table_flags;
		*out_table = pmd;
		*out_entry = paging_pmd_offset(pmd, vaddr);
		return 0;
	}
	if(*p4d_e & PAGE_PS) return -EEXIST;

	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);
	if(!(*pud_e & PAGE_P)) {
		page_t *pmd_page = alloc_page_table();
		if(!pmd_page) return -ENOMEM;
		*pud_e = pmem_paddr_from_page(pmd_page) | table_flags;
		pmd_t *pmd = (pmd_t *)vmem_higher_half_from_page(pmd_page);
		*out_table = pmd;
		*out_entry = paging_pmd_offset(pmd, vaddr);
		return 0;
	}
	if(*pud_e & PAGE_PS) return -EEXIST;

	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	*out_table = pmd;
	*out_entry = paging_pmd_offset(pmd, vaddr);
	return 0;
}

pte_t *paging_lookup_pte(pgd_t *pgd, uintptr_t vaddr) {
	if(!pgd || !paging_vaddr_canonical(vaddr)) return NULL;
	return paging_walk_pte_domain(pgd, vaddr, false,
		vaddr < USER_CANONICAL_TOP);
}

/*
 * 只读地取一个 4 KiB 页的生效权限：命中 2 MiB / 1 GiB 叶子时按叶子算，
 * 不拆分、也不分配页表。
 *
 * paging_lookup_pte() 是给"要改这一页"的人用的，它在叶子上返回 NULL；
 * 拿那个 NULL 判"可访问"，就会把合法的大页映射判成不存在。
 */
bool paging_user_effective_flags(pgd_t *pgd, uintptr_t vaddr,
		page_entry_t *flags) {
	if(!pgd || !flags || !paging_vaddr_canonical(vaddr)) return false;
	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
	if(!(*p4d_e & PAGE_P)) return false;
	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);
	if(!(*pud_e & PAGE_P)) return false;
	if(*pud_e & PAGE_PS) {
		*flags = *pud_e;
		return true;
	}
	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
	if(!(*pmd_e & PAGE_P)) return false;
	if(*pmd_e & PAGE_PS) {
		*flags = *pmd_e;
		return true;
	}
	*flags = *paging_pte_offset(paging_pmde_to_pte(pmd_e), vaddr);
	return (*flags & PAGE_P) != 0;
}

int paging_map_unlocked(pgd_t *pgd, uintptr_t vaddr, uintptr_t phys, page_entry_t flags) {
	if(!pgd || !paging_vaddr_canonical(vaddr)
			|| !paging_phys_addr_valid(phys)
			|| (vaddr & MEM_4KMASK) || (phys & (MEM_4KMASK | PAGE_NX))
			|| (flags & ~PAGE_4K_CALLER_FLAGS))
		return -EINVAL;
	pte_t *pte = paging_ensure_pte(pgd, vaddr);
	if(!pte) return -ENOMEM;

	*pte = (phys & ~PAGE_FLAGMASK) | flags | PAGE_P;
	paging_invlpg(vaddr);
	return 0;
}

int paging_map_noreplace_unlocked(pgd_t *pgd, uintptr_t vaddr, uintptr_t phys,
	page_entry_t flags) {
	if(!pgd || !paging_vaddr_canonical(vaddr)
			|| !paging_phys_addr_valid(phys)
			|| (vaddr & MEM_4KMASK) || (phys & (MEM_4KMASK | PAGE_NX))
			|| (flags & ~PAGE_4K_CALLER_FLAGS))
		return -EINVAL;
	uintptr_t existing;
	if(paging_translate(pgd, vaddr, &existing) == 0) return -EEXIST;
	pte_t *pte = paging_ensure_pte(pgd, vaddr);
	if(!pte) return -ENOMEM;
	if(*pte & PAGE_P) return -EEXIST;

	*pte = (phys & ~PAGE_FLAGMASK) | flags | PAGE_P;
	paging_invlpg(vaddr);
	return 0;
}

int paging_map_2m_noreplace_unlocked(pgd_t *pgd, uintptr_t vaddr,
		uintptr_t phys, page_entry_t flags) {
	if(!pgd || !paging_vaddr_canonical(vaddr)
			|| !paging_phys_addr_valid(phys)
			|| (vaddr & MEM_2MMASK) || (phys & MEM_2MMASK)
			|| (phys & PAGE_NX) || (flags & ~PAGE_2M_CALLER_FLAGS))
		return -EINVAL;

	pmd_t *table;
	pmd_t *entry;
	int ret = paging_ensure_pmd_table(pgd, vaddr, &table, &entry);
	if(ret != 0) return ret;
	(void)table;
	if(*entry & PAGE_P) return -EEXIST;

	*entry = (phys & ~(MEM_2M - 1)) | flags | PAGE_P | PAGE_PS;
	paging_invlpg(vaddr);
	return 0;
}

int paging_map_user_physical_uc_nx_unlocked(pgd_t *pgd, uintptr_t vaddr,
		uintptr_t phys, bool writable) {
	page_entry_t flags = PAGE_US | PAGE_NX | PAGE_CD | PAGE_WT;
	if(writable) flags |= PAGE_RW;
	return paging_map_noreplace_unlocked(pgd, vaddr, phys, flags);
}

int paging_protect_unlocked(pgd_t *pgd, uintptr_t vaddr, page_entry_t flags) {
	if(!pgd || !paging_vaddr_canonical(vaddr) || (vaddr & MEM_4KMASK)
			|| (flags & ~PAGE_4K_CALLER_FLAGS)) return -EINVAL;
	uintptr_t existing;
	if(paging_translate(pgd, vaddr, &existing) != 0) return -ENOENT;
	/*
	 * lookup(alloc=false) 遇到 PMD.PS 会返回 NULL；这里先确认 present，
	 * 再允许 ensure 为 partial protect 拆分 2 MiB/1 GiB leaf。拆分失败是
	 * -ENOMEM，不能伪装成 not mapped。
	 */
	pte_t *pte = paging_walk_pte_domain(pgd, vaddr, true,
		vaddr < USER_CANONICAL_TOP);
	if(!pte) return -ENOMEM;

	uintptr_t phys = *pte & ~PAGE_FLAGMASK;
	*pte = phys | flags | PAGE_P;
	paging_invlpg(vaddr);
	return 0;
}

void paging_reclaim_batch_init(paging_reclaim_batch_t *batch) {
	list_init(&batch->pages);
}

void paging_reclaim_batch_release(paging_reclaim_batch_t *batch) {
	list_node_t *node;
	while((node = list_pop(&batch->pages))) {
		page_t *page = container_of(node, page_t, buddy_priv.node);
		page->flags &= ~PG_PAGETABLE;
		buddy_free(page);
	}
}

static bool paging_table_empty(page_entry_t *table) {
	for(size_t i = 0; i < PAGE_TABLE_ENTRIES; i++)
		if(table[i] & PAGE_P) return false;
	return true;
}

static void paging_reclaim_table(page_entry_t *parent_entry,
	page_entry_t *table, paging_reclaim_batch_t *reclaim) {
	*parent_entry = 0;
	page_t *page = vmem_higher_half_to_page(table);
	list_init(&page->buddy_priv.node);
	list_append(&reclaim->pages, &page->buddy_priv.node);
}

int paging_unmap_2m_unlocked(pgd_t *pgd, uintptr_t vaddr,
		paging_reclaim_batch_t *reclaim) {
	if(!pgd || !reclaim || !paging_vaddr_canonical(vaddr)
			|| (vaddr & MEM_2MMASK)) return -EINVAL;
	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
	if(!(*p4d_e & PAGE_P) || (*p4d_e & PAGE_PS)) return -ENOENT;

	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);
	if(!(*pud_e & PAGE_P) || (*pud_e & PAGE_PS)) return -ENOENT;

	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
	if(!(*pmd_e & PAGE_P)) return -ENOENT;
	if(!(*pmd_e & PAGE_PS)) return -EINVAL;

	*pmd_e = 0;
	paging_invlpg(vaddr);
	if(paging_table_empty(pmd)) {
		paging_reclaim_table(pud_e, pmd, reclaim);
		if(paging_table_empty(pud))
			paging_reclaim_table(p4d_e, pud, reclaim);
	}
	return 0;
}

int paging_unmap_unlocked(pgd_t *pgd, uintptr_t vaddr,
	paging_reclaim_batch_t *reclaim) {
	if(!pgd || !reclaim || !paging_vaddr_canonical(vaddr)
			|| (vaddr & MEM_4KMASK)) return -EINVAL;
	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
	if(!(*p4d_e & PAGE_P)) goto not_mapped;
	if(*p4d_e & PAGE_PS) goto not_mapped;

	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);
	if(!(*pud_e & PAGE_P)) goto not_mapped;
	if(*pud_e & PAGE_PS) goto not_mapped;

	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
	if(!(*pmd_e & PAGE_P)) goto not_mapped;
	if(*pmd_e & PAGE_PS) {
		if(split_2mb_page(pmd_e, vaddr, NULL) != 0) return -ENOMEM;
	}

	pte_t *pte = paging_pmde_to_pte(pmd_e);
	pte_t *pte_e = paging_pte_offset(pte, vaddr);

	if(!(*pte_e & PAGE_P)) goto not_mapped;
	*pte_e = 0;
	paging_invlpg(vaddr);

	if(paging_table_empty(pte)) {
		paging_reclaim_table(pmd_e, pte, reclaim);
		if(paging_table_empty(pmd)) {
			paging_reclaim_table(pud_e, pmd, reclaim);
			if(paging_table_empty(pud)) {
				paging_reclaim_table(p4d_e, pud, reclaim);
			}
		}
	}

	return 0;

not_mapped:
	return -ENOENT;
}

static void paging_shootdown_after_mutation(pgd_t *pgd, uintptr_t vaddr, int mutation_result) {
	if(mutation_result < 0) return;
	if(vaddr >= USER_CANONICAL_TOP) paging_tlb_shootdown_kernel(vaddr);
	else paging_tlb_shootdown(pgd, vaddr);
}

void paging_flush_tlb(pgd_t *pgd, uintptr_t vaddr) {
	if(!paging_vaddr_canonical(vaddr)) return;
	if(vaddr >= USER_CANONICAL_TOP) paging_tlb_shootdown_kernel(vaddr);
	else paging_tlb_shootdown(pgd, vaddr);
}

int paging_map(pgd_t *pgd, uintptr_t vaddr, uintptr_t phys,
	page_entry_t flags) {
	irq_flags_t irq_flags = irq_spinlock_acquire(&paging_lock);
	int ret = paging_map_unlocked(pgd, vaddr, phys, flags);
	irq_spinlock_release(&paging_lock, irq_flags);
	paging_shootdown_after_mutation(pgd, vaddr, ret);
	return ret;
}

int paging_map_noreplace(pgd_t *pgd, uintptr_t vaddr, uintptr_t phys,
	page_entry_t flags) {
	irq_flags_t irq_flags = irq_spinlock_acquire(&paging_lock);
	int ret = paging_map_noreplace_unlocked(pgd, vaddr, phys, flags);
	irq_spinlock_release(&paging_lock, irq_flags);
	paging_shootdown_after_mutation(pgd, vaddr, ret);
	return ret;
}

int paging_map_2m_noreplace(pgd_t *pgd, uintptr_t vaddr, uintptr_t phys,
	page_entry_t flags) {
	irq_flags_t irq_flags = irq_spinlock_acquire(&paging_lock);
	int ret = paging_map_2m_noreplace_unlocked(pgd, vaddr, phys, flags);
	irq_spinlock_release(&paging_lock, irq_flags);
	paging_shootdown_after_mutation(pgd, vaddr, ret);
	return ret;
}



int paging_unmap(pgd_t *pgd, uintptr_t vaddr) {
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	irq_flags_t irq_flags = irq_spinlock_acquire(&paging_lock);
	int ret = paging_unmap_unlocked(pgd, vaddr, &reclaim);
	irq_spinlock_release(&paging_lock, irq_flags);
	paging_shootdown_after_mutation(pgd, vaddr, ret);
	paging_reclaim_batch_release(&reclaim);
	return ret;
}

int paging_unmap_2m(pgd_t *pgd, uintptr_t vaddr) {
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	irq_flags_t irq_flags = irq_spinlock_acquire(&paging_lock);
	int ret = paging_unmap_2m_unlocked(pgd, vaddr, &reclaim);
	irq_spinlock_release(&paging_lock, irq_flags);
	paging_shootdown_after_mutation(pgd, vaddr, ret);
	paging_reclaim_batch_release(&reclaim);
	return ret;
}

int paging_translate(pgd_t *pgd, uintptr_t vaddr, uintptr_t *out_paddr) {
	if(!pgd || !out_paddr || !paging_vaddr_canonical(vaddr)) return -EINVAL;
	*out_paddr = 0;
	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
	if(!(*p4d_e & PAGE_P) || (*p4d_e & PAGE_PS)) return -ENOENT;

	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);
	if(!(*pud_e & PAGE_P)) return -ENOENT;
	if(*pud_e & PAGE_PS) {
		*out_paddr = paging_leaf_base(*pud_e, 30)
			| (vaddr & ((1ULL << 30) - 1));
		return 0;
	}

	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
	if(!(*pmd_e & PAGE_P)) return -ENOENT;
	if(*pmd_e & PAGE_PS) {
		*out_paddr = paging_leaf_base(*pmd_e, 21)
			| (vaddr & ((1ULL << 21) - 1));
		return 0;
	}

	pte_t *pte = paging_pmde_to_pte(pmd_e);
	pte_t *pte_e = paging_pte_offset(pte, vaddr);
	if(!(*pte_e & PAGE_P)) return -ENOENT;

	*out_paddr = (*pte_e & ~PAGE_FLAGMASK) | (vaddr & MEM_4KMASK);
	return 0;
}

static bool paging_reflag_direct_2m_uc(uintptr_t paddr) {
	uintptr_t vaddr = vmem_higher_half(paddr);
	pgd_t *pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	bool changed = false;
	irq_flags_t irq_flags = irq_spinlock_acquire(&paging_lock);

	pgd_t *pgd_e = paging_pgd_offset(pgd, vaddr);
	p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
	p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
	if(!(*p4d_e & PAGE_P) || (*p4d_e & PAGE_PS)) goto done;
	pud_t *pud = paging_p4de_to_pud(p4d_e);
	pud_t *pud_e = paging_pud_offset(pud, vaddr);
	if(!(*pud_e & PAGE_P) || (*pud_e & PAGE_PS)) goto done;
	pmd_t *pmd = paging_pude_to_pmd(pud_e);
	pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
	if(!(*pmd_e & PAGE_P) || !(*pmd_e & PAGE_PS)
			|| paging_leaf_base(*pmd_e, PMD_SHIFT) != paddr)
		goto done;

	*pmd_e = paddr | PAGE_P | PAGE_RW | PAGE_PS | PAGE_NX | PAGE_CD | PAGE_WT;
	paging_invlpg(vaddr);
	changed = true;

done:
	irq_spinlock_release(&paging_lock, irq_flags);
	if(changed) paging_tlb_shootdown_kernel(vaddr);
	return changed;
}

static int paging_reflag_direct_4k_uc(uintptr_t paddr) {
	uintptr_t vaddr = vmem_higher_half(paddr);
	pgd_t *pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	irq_flags_t irq_flags = irq_spinlock_acquire(&paging_lock);
	uintptr_t translated;
	int ret = paging_translate(pgd, vaddr, &translated);
	if(ret != 0 || translated != paddr) {
		irq_spinlock_release(&paging_lock, irq_flags);
		return -ENOENT;
	}

	pte_t *pte = paging_ensure_pte(pgd, vaddr);
	if(!pte) {
		irq_spinlock_release(&paging_lock, irq_flags);
		return -ENOMEM;
	}
	if(!(*pte & PAGE_P) || paging_leaf_base(*pte, PTE_SHIFT) != paddr) {
		irq_spinlock_release(&paging_lock, irq_flags);
		return -EPERM;
	}

	*pte = paddr | PAGE_P | PAGE_RW | PAGE_NX | PAGE_CD | PAGE_WT;
	paging_invlpg(vaddr);
	irq_spinlock_release(&paging_lock, irq_flags);
	paging_tlb_shootdown_kernel(vaddr);
	return 0;
}

bool paging_physical_range_in_direct_map_window(uintptr_t paddr, size_t size) {
	if(size == 0 || paddr >= g_direct_map_phys_limit
			|| size > g_direct_map_phys_limit - paddr)
		return false;
	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	uintptr_t first = paddr & ~MEM_4KMASK;
	uintptr_t last = (paddr + size - 1) & ~MEM_4KMASK;
	for(uintptr_t page = first;; page += MEM_4K) {
		uintptr_t translated;
		if(paging_translate(kernel_pgd, vmem_higher_half(page), &translated) != 0
				|| translated != page)
			return false;
		if(page == last) break;
	}
	return true;
}

int paging_direct_map_set_uc(uintptr_t paddr, size_t size,
		uintptr_t *out_vaddr) {
	if(!out_vaddr) return -EINVAL;
	*out_vaddr = 0;
	if(size == 0 || !paging_phys_addr_valid(paddr)
			|| size - 1 > UINTPTR_MAX - paddr)
		return -EINVAL;

	uintptr_t last = paddr + size - 1;
	if(!paging_phys_addr_valid(last) || last >= g_direct_map_phys_limit)
		return -EINVAL;
	uintptr_t page_begin = paddr & ~MEM_4KMASK;
	uintptr_t page_end = last & ~MEM_4KMASK;

	for(uintptr_t page = page_begin; page <= page_end;) {
		if((page & (MEM_2M - 1)) == 0
				&& page_end - page >= MEM_2M - MEM_4K
				&& paging_reflag_direct_2m_uc(page)) {
			page += MEM_2M;
			continue;
		}
		int ret = paging_reflag_direct_4k_uc(page);
		if(ret != 0) return ret;
		if(page == page_end) break;
		page += MEM_4K;
	}

	*out_vaddr = vmem_higher_half(paddr);
	return 0;
}

bool paging_direct_map_range_quarantined(uintptr_t paddr, size_t size) {
	if(size == 0 || (paddr & MEM_4KMASK) || (size & MEM_4KMASK)
			|| paddr >= g_direct_map_phys_limit
			|| size > g_direct_map_phys_limit - paddr)
		return false;
	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	for(size_t offset = 0; offset < size; offset += MEM_4K) {
		pte_t *pte = paging_lookup_pte(kernel_pgd,
			vmem_higher_half(paddr + offset));
		if(pte && (*pte & PAGE_P)) return false;
		uintptr_t translated;
		if(paging_translate(kernel_pgd, paddr + offset, &translated) == 0)
			return false;
	}
	return true;
}

int paging_direct_map_quarantine_mmio(uintptr_t paddr, size_t size) {
	if(size == 0 || (paddr & MEM_4KMASK) || (size & MEM_4KMASK)
			|| !paging_phys_addr_valid(paddr)
			|| !paging_phys_addr_valid(paddr + size - 1)
			|| paddr >= g_direct_map_phys_limit
			|| size > g_direct_map_phys_limit - paddr)
		return -EINVAL;
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node)
		if(cpu != (cpu_t *)per_cpu
				&& (atomic_load(&cpu->flags, ATOMIC_ACQUIRE) & CPU_STARTED))
			return -EBUSY;
	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	irq_flags_t flags = irq_spinlock_acquire(&paging_lock);
	for(size_t offset = 0; offset < size; offset += MEM_4K) {
		uintptr_t page = paddr + offset;
		uintptr_t vaddr = vmem_higher_half(page);
		pgd_t *pgd_e = paging_pgd_offset(kernel_pgd, vaddr);
		p4d_t *p4d = paging_pgde_to_p4d(pgd_e);
		p4d_t *p4d_e = paging_p4d_offset(p4d, vaddr);
		if(!(*p4d_e & PAGE_P) || (*p4d_e & PAGE_PS)) goto invalid;
		pud_t *pud = paging_p4de_to_pud(p4d_e);
		pud_t *pud_e = paging_pud_offset(pud, vaddr);
		if(!(*pud_e & PAGE_P) || (*pud_e & PAGE_PS)) goto invalid;
		pmd_t *pmd = paging_pude_to_pmd(pud_e);
		pmd_t *pmd_e = paging_pmd_offset(pmd, vaddr);
		if(!(*pmd_e & PAGE_P)) continue;
		if(*pmd_e & PAGE_PS) {
			if(paging_leaf_base(*pmd_e, PMD_SHIFT)
					!= (page & ~(MEM_2M - 1))) goto invalid;
			if(split_2mb_page(pmd_e, vaddr, NULL) != 0) {
				irq_spinlock_release(&paging_lock, flags);
				return -ENOMEM;
			}
		}
		pte_t *pte = paging_pmde_to_pte(pmd_e);
		pte_t *pte_e = paging_pte_offset(pte, vaddr);
		if(!(*pte_e & PAGE_P)) continue;
		if(paging_leaf_base(*pte_e, PTE_SHIFT) != page) goto invalid;
		*pte_e = 0;
		paging_invlpg(page);
		paging_invlpg(vaddr);
	}
	irq_spinlock_release(&paging_lock, flags);
	asm volatile("wbinvd" ::: "memory");
	for(size_t offset = 0; offset < size; offset += MEM_4K) {
		paging_tlb_shootdown_kernel(paddr + offset);
		paging_tlb_shootdown_kernel(vmem_higher_half(paddr + offset));
	}
	return paging_direct_map_range_quarantined(paddr, size) ? 0 : -EIO;

invalid:
	irq_spinlock_release(&paging_lock, flags);
	return -EPERM;
}

bool paging_user_is_accessible(pgd_t *pgd, uintptr_t vaddr, uint32_t access) {
	if(access == 0 || (access & ~USER_ACCESS_MASK)) return false;

	page_entry_t entry;
	if(!paging_user_effective_flags(pgd, vaddr, &entry)) return false;
	if(!(entry & PAGE_US)) return false;
	if((access & USER_ACCESS_WRITE) && !(entry & PAGE_RW)) return false;
	if((access & USER_ACCESS_EXECUTE) && (entry & PAGE_NX)) return false;
	return true;
}

bool paging_user_stack_check_range(pgd_t *pgd, uintptr_t vaddr, size_t size) {
	if(size == 0 || size > UINTPTR_MAX - vaddr) return false;

	uintptr_t begin = vaddr & ~MEM_4KMASK;
	uintptr_t end = (vaddr + size - 1) & ~MEM_4KMASK;
	for(uintptr_t addr = begin; addr <= end; addr += MEM_4K) {
		if (addr > UINTPTR_MAX - MEM_4K) return false;

		page_entry_t entry;

		if(!paging_user_effective_flags(pgd, addr, &entry)
			|| !(entry & PAGE_US) || !(entry & PAGE_RW) || !(entry & PAGE_NX))
			return false;
	}

	return true;
}

static bool guarded_stack_page_is_unmapped(pgd_t *kernel_pgd,
	uintptr_t vaddr) {
	pte_t *pte = paging_lookup_pte(kernel_pgd, vaddr);
	return !pte || !(*pte & PAGE_P);
}

static void guarded_stack_verify_guards(pgd_t *kernel_pgd,
	uintptr_t lower_guard, uintptr_t upper_guard) {
	if(!guarded_stack_page_is_unmapped(kernel_pgd, lower_guard)
			|| !guarded_stack_page_is_unmapped(kernel_pgd, upper_guard))
		panic("paging: guarded stack guard page is mapped");
}

static int guarded_stack_alloc(uint8_t buddy_order,
	guarded_stack_mapping_t *out) {
	if(!out || buddy_order > 3) return -EINVAL;
	uint8_t usable_pages = 1U << buddy_order;

	page_t *page_block = buddy_alloc(ZONE_NORMAL, buddy_order);
	if(!page_block) return -ENOMEM;

	size_t slot = GUARDED_STACK_ARENA_SLOTS;
	irq_flags_t irq_flags = irq_spinlock_acquire(&kernel_stack_lock);
	for(size_t i = 0; i < GUARDED_STACK_ARENA_SLOTS; i++) {
		if(guarded_stack_bitmap[i / 64] & BIT(i % 64)) continue;

		guarded_stack_bitmap[i / 64] |= BIT(i % 64);
		slot = i;
		break;
	}
	irq_spinlock_release(&kernel_stack_lock, irq_flags);

	if(slot == GUARDED_STACK_ARENA_SLOTS) {
		buddy_free(page_block);
		return -ENOSPC;
	}

	uintptr_t slot_base = GUARDED_STACK_ARENA_BASE
		+ slot * GUARDED_STACK_SLOT_PAGES * MEM_4K;
	uintptr_t usable_bottom = slot_base + GUARDED_STACK_GUARD_PAGES * MEM_4K;
	uintptr_t usable_top = usable_bottom + usable_pages * MEM_4K;
	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	guarded_stack_verify_guards(kernel_pgd, slot_base, usable_top);
	for(size_t i = 0; i < usable_pages; i++) {
		uintptr_t phys = pmem_paddr_from_page(page_block) + i * MEM_4K;
		int ret = paging_map_noreplace(
			kernel_pgd, usable_bottom + i * MEM_4K, phys, PAGE_RW | PAGE_NX);

		if(ret != 0) {
			while(i > 0)
				paging_unmap(kernel_pgd, usable_bottom + (--i) * MEM_4K);

			irq_flags = irq_spinlock_acquire(&kernel_stack_lock);
			guarded_stack_bitmap[slot / 64] &= ~BIT(slot % 64);
			irq_spinlock_release(&kernel_stack_lock, irq_flags);
			buddy_free(page_block);

			return ret;
		}
	}

	out->slot_base = slot_base;
	out->usable_bottom = usable_bottom;
	out->usable_top = usable_top;
	out->page_block = page_block;
	out->usable_pages = usable_pages;
	return 0;
}

int paging_thread_kernel_stack_alloc(guarded_stack_mapping_t *out) {
	return guarded_stack_alloc(THREAD_KERNEL_STACK_USABLE_PAGES_ORDER, out);
}

int paging_ist_stack_alloc(guarded_stack_mapping_t *out) {
	return guarded_stack_alloc(IST_STACK_USABLE_PAGES_ORDER, out);
}

void paging_guarded_stack_release(guarded_stack_mapping_t *stack) {
	if(!stack || !stack->page_block) return;

	pgd_t *kernel_pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	guarded_stack_verify_guards(kernel_pgd,
		stack->slot_base, stack->usable_top);

	for(size_t i = 0; i < stack->usable_pages; i++) {
		if(paging_unmap(kernel_pgd,
				stack->usable_bottom + i * MEM_4K) < 0)
			panic("paging: guarded stack usable page is not mapped");
	}
	guarded_stack_verify_guards(kernel_pgd,
		stack->slot_base, stack->usable_top);

	size_t slot = (stack->slot_base - GUARDED_STACK_ARENA_BASE)
		/ (GUARDED_STACK_SLOT_PAGES * MEM_4K);
	irq_flags_t irq_flags = irq_spinlock_acquire(&kernel_stack_lock);
	guarded_stack_bitmap[slot / 64] &= ~BIT(slot % 64);
	irq_spinlock_release(&kernel_stack_lock, irq_flags);
	buddy_free(stack->page_block);
	memset(stack, 0, sizeof(*stack));
}

static void paging_destroy_level(page_entry_t *table, int level) {
	for(size_t i = 0; i < PAGE_TABLE_ENTRIES; i++) {
		page_entry_t entry = table[i];
		if(!(entry & PAGE_P)) continue;
		if(level == 1 || (entry & PAGE_PS)) {
			table[i] = 0;
			continue;
		}
		page_entry_t *child = paging_entry_to_table(entry);
		paging_destroy_level(child, level - 1);
		page_t *page = vmem_higher_half_to_page(child);
		page->flags &= ~PG_PAGETABLE;
		buddy_free(page);
		table[i] = 0;
	}
}

void paging_destroy_user_root(pgd_t *pgd) {
	if(!pgd) return;
	for(size_t i = 0; i < PAGE_TABLE_KERNEL_HALF_INDEX; i++) {
		page_entry_t entry = pgd[i];
		if(!(entry & PAGE_P)) continue;
		page_entry_t *child = paging_entry_to_table(entry);
		paging_destroy_level(child, 3);
		page_t *page = vmem_higher_half_to_page(child);
		page->flags &= ~PG_PAGETABLE;
		buddy_free(page);
		pgd[i] = 0;
	}
	page_t *root_page = vmem_higher_half_to_page(pgd);
	root_page->flags &= ~PG_PAGETABLE;
	buddy_free(root_page);
}
