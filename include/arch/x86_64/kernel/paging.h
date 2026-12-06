#pragma once

#include <kernel/machine_conf.h>

#include <mm/vmem.h>

#define PAGE_P BIT(0)
#define PAGE_RW BIT(1)
#define PAGE_US BIT(2)
#define PAGE_WT BIT(3)
#define PAGE_CD BIT(4)
#define PAGE_AC BIT(5)
#define PAGE_PS BIT(7)
#define PAGE_PAT_LARGE BIT(12)
#define PAGE_NX BIT(63)
#define PAGE_FLAGMASK (MEM_4KMASK | PAGE_NX)
#define PAGE_2M_CALLER_FLAGS (PAGE_US | PAGE_RW | PAGE_NX | PAGE_WT | PAGE_CD)
#define X86_PAT_STANDARD 0x0007040600070406ULL

#define PAGE_TABLE_INDEX_BITS 9
#define PAGE_TABLE_INDEX_MASK 0x1ff
#define PAGE_TABLE_ENTRIES 512
#define PAGE_TABLE_KERNEL_HALF_INDEX 256
#define AP_BOOTSTRAP_PADDR 0x6000

#define GUARDED_STACK_ARENA_BASE 0xffffff0000000000ULL
#define GUARDED_STACK_GUARD_PAGES 1
#define THREAD_KERNEL_STACK_USABLE_PAGES_ORDER (3)
#define THREAD_KERNEL_STACK_USABLE_PAGES                                       \
	(1 << THREAD_KERNEL_STACK_USABLE_PAGES_ORDER)
#define IST_STACK_USABLE_PAGES_ORDER (2)
#define IST_STACK_USABLE_PAGES (1 << IST_STACK_USABLE_PAGES_ORDER)
#define GUARDED_STACK_SLOT_PAGES                                               \
	(GUARDED_STACK_GUARD_PAGES * 2 + THREAD_KERNEL_STACK_USABLE_PAGES)
#define GUARDED_STACK_ARENA_SLOTS 4096
#define USER_CANONICAL_TOP 0x0000800000000000ULL

#define USER_ACCESS_READ BIT(0)
#define USER_ACCESS_WRITE BIT(1)
#define USER_ACCESS_EXECUTE BIT(2)
#define USER_ACCESS_MASK                                                       \
	(USER_ACCESS_READ | USER_ACCESS_WRITE | USER_ACCESS_EXECUTE)

#define P4D_SHIFT (PUD_SHIFT + 9)
#define PUD_SHIFT (PMD_SHIFT + 9)
#define PMD_SHIFT (PTE_SHIFT + 9)
#define PTE_SHIFT MEM_4KSHIFT

typedef unsigned long page_entry_t;
typedef page_entry_t pgd_t;
typedef page_entry_t p4d_t;
typedef page_entry_t pud_t;
typedef page_entry_t pmd_t;
typedef page_entry_t pte_t;

#ifdef ZERO_HOST_TEST
typedef struct early_pagetable_test_region {
	uintptr_t base;
	uint64_t page_count;
	uint8_t cache_selector;
	bool no_execute;
} early_pagetable_test_region_t;

typedef struct early_pagetable_test_range {
	uintptr_t physical_start;
	uint64_t page_count;
} early_pagetable_test_range_t;

size_t early_pagetable_test_collect(pgd_t *pgd,
	early_pagetable_test_region_t *out_regions, size_t region_capacity,
	early_pagetable_test_range_t *out_ranges, size_t range_capacity,
	size_t *out_mapping_range_count, uint8_t physical_address_bits);
uint64_t early_pagetable_test_leaf_flags(uint8_t cache_selector,
	bool no_execute, bool large);
bool early_pagetable_test_2m_leaf(uint8_t cache_selector, bool no_execute,
	bool split_attributes, uint64_t *out_entry);
#endif

typedef struct paging_reclaim_batch {
	list_node_t pages;
} paging_reclaim_batch_t;

/* bootstrap higher-half direct map 覆盖的物理地址上界（exclusive）。 */
extern uintptr_t g_direct_map_phys_limit;

typedef struct kernel_stack_mapping {
	uintptr_t slot_base;
	uintptr_t usable_bottom;
	uintptr_t usable_top;

	// buddy连续物理页块的首页 覆盖整个stack
	page_t *page_block;
	uint8_t usable_pages;
} guarded_stack_mapping_t;

static inline bool paging_pdpe1gb_usable() {
	return g_machine_conf.config0 & MC_0_PDPE1GB;
}

static inline bool paging_vaddr_canonical(uintptr_t address) {
	return (uintptr_t)(((int64_t)(address << 16)) >> 16) == address;
}

static inline bool paging_phys_addr_valid(uintptr_t address) {
	uint8_t bits = g_machine_conf.physical_address_bits;
	return bits >= 32 && bits <= 52 && (address >> bits) == 0;
}

static inline bool paging_entry_phys_addr(page_entry_t entry,
		uintptr_t alignment, bool large_leaf, uintptr_t *out_address) {
	uint8_t bits = g_machine_conf.physical_address_bits;
	if(bits < 32 || bits > 52 || !alignment || (alignment & (alignment - 1)))
		return false;
	uint64_t architectural_address = entry & ((BIT(52) - 1) & ~MEM_4KMASK);
	if(large_leaf)
		architectural_address &= ~PAGE_PAT_LARGE;
	uint64_t valid_address = (BIT(bits) - 1) & ~MEM_4KMASK;
	if((architectural_address & ~valid_address)
			|| (architectural_address & (alignment - 1)))
		return false;
	*out_address = (uintptr_t)architectural_address;
	return true;
}

static inline int paging_p4d_index(uintptr_t address) {
	return (address >> P4D_SHIFT) & PAGE_TABLE_INDEX_MASK;
}

static inline int paging_pud_index(uintptr_t address) {
	return (address >> PUD_SHIFT) & PAGE_TABLE_INDEX_MASK;
}

static inline int paging_pmd_index(uintptr_t address) {
	return (address >> PMD_SHIFT) & PAGE_TABLE_INDEX_MASK;
}

static inline int paging_pte_index(uintptr_t address) {
	return (address >> PTE_SHIFT) & PAGE_TABLE_INDEX_MASK;
}

static inline pgd_t *paging_pgd_offset(pgd_t *pgd, uintptr_t address) {
	(void)address;
	return pgd;
}

static inline p4d_t *paging_p4d_offset(p4d_t *p4d, uintptr_t address) {
	return p4d + paging_p4d_index(address);
}

static inline pud_t *paging_pud_offset(pud_t *pud, uintptr_t address) {
	return pud + paging_pud_index(address);
}

static inline pmd_t *paging_pmd_offset(pmd_t *pmd, uintptr_t address) {
	return pmd + paging_pmd_index(address);
}

static inline pte_t *paging_pte_offset(pte_t *pte, uintptr_t address) {
	return pte + paging_pte_index(address);
}

static inline page_entry_t *paging_entry_to_table(page_entry_t entry_val) {
	return (page_entry_t *)vmem_higher_half(entry_val & ~MEM_4KMASK);
}

static inline p4d_t *paging_pgde_to_p4d(pgd_t *pgd) {
	return pgd;
}

static inline pud_t *paging_p4de_to_pud(p4d_t *p4d) {
	return (pud_t *)paging_entry_to_table(*p4d);
}

static inline pmd_t *paging_pude_to_pmd(pud_t *pud) {
	return (pmd_t *)paging_entry_to_table(*pud);
}

static inline pte_t *paging_pmde_to_pte(pmd_t *pmd) {
	return (pte_t *)paging_entry_to_table(*pmd);
}

static inline uintptr_t paging_leaf_base(page_entry_t entry, int level_shift) {
	return (entry & ~PAGE_FLAGMASK) & ~((1ULL << level_shift) - 1);
}

static inline void paging_invlpg(uintptr_t vaddr) {
	asm volatile("invlpg (%0)" : : "r"(vaddr) : "memory");
}

pgd_t *paging_create_pgd(void);
void paging_cache_type_init(void);
void paging_init_smp(void);
void paging_direct_map_finalize_nx(void);
/* AP启动期间保持共享identity/direct-map leaf为RWX，全部ready后再收紧为RX。 */
void paging_ap_bootstrap_prepare_rwx(void);
void paging_ap_bootstrap_finalize_rx(void);
pte_t *paging_lookup_pte(pgd_t *pgd, uintptr_t vaddr);
/* 只读的生效权限（含大页叶子）；不拆分、不分配。 */
bool paging_user_effective_flags(pgd_t *pgd, uintptr_t vaddr,
		page_entry_t *flags);
/*
 * 自动锁定入口只用于共享 kernel 高半，或尚未发布给 address_space_t 的独立 PGD。
 * 受管理的用户低半必须持有 address_space_t::page_table_lock 并调用下方 unlocked
 * 入口；两套锁不能并发保护同一个用户页表。
 */
int paging_map(pgd_t *pgd, uintptr_t vaddr, uintptr_t phys, page_entry_t flags);
int paging_map_noreplace(pgd_t *pgd,
												 uintptr_t vaddr,
												 uintptr_t phys,
												 page_entry_t flags);
int paging_unmap(pgd_t *pgd, uintptr_t vaddr);

/*
 * 调用者已持有对应 page-table domain 的锁时使用，只修改页表项，不执行同步
 * shootdown。释放锁后必须对每个成功修改的地址调用 paging_flush_tlb()。
 */
int paging_map_unlocked(pgd_t *pgd,
												uintptr_t vaddr,
												uintptr_t phys,
												page_entry_t flags);
int paging_map_noreplace_unlocked(pgd_t *pgd,
														uintptr_t vaddr,
														uintptr_t phys,
														page_entry_t flags);
/*
 * 2 MiB leaf（PMD.PS）路径。vaddr/phys 必须按 2 MiB 对齐，flags 只接受
 * PAGE_2M_CALLER_FLAGS；整个 2 MiB 必须为空。unlocked 版本由调用者持有
 * page-table domain 锁并自行 shootdown。
 */
int paging_map_2m_noreplace(pgd_t *pgd, uintptr_t vaddr, uintptr_t phys,
	page_entry_t flags);
int paging_map_2m_noreplace_unlocked(pgd_t *pgd, uintptr_t vaddr,
	uintptr_t phys, page_entry_t flags);
/* 清除一个完整的 PMD.PS leaf；4 KiB table 映射返回 -EINVAL。 */
int paging_unmap_2m(pgd_t *pgd, uintptr_t vaddr);
int paging_unmap_2m_unlocked(pgd_t *pgd, uintptr_t vaddr,
	paging_reclaim_batch_t *reclaim);
/* Dedicated device path: user, NX, UC; writable is the only selectable bit. */
int paging_map_user_physical_uc_nx_unlocked(pgd_t *pgd, uintptr_t vaddr,
	uintptr_t phys, bool writable);
int paging_protect_unlocked(pgd_t *pgd, uintptr_t vaddr, page_entry_t flags);
void paging_reclaim_batch_init(paging_reclaim_batch_t *batch);
void paging_reclaim_batch_release(paging_reclaim_batch_t *batch);
int paging_unmap_unlocked(pgd_t *pgd, uintptr_t vaddr,
	paging_reclaim_batch_t *reclaim);
void paging_flush_tlb(pgd_t *pgd, uintptr_t vaddr);
void paging_service_pending_tlb(void);
int paging_translate(pgd_t *pgd, uintptr_t vaddr, uintptr_t *out_paddr);
/* Overflow-safe containment check; this does not inspect current PTE presence. */
bool paging_physical_range_in_direct_map_window(uintptr_t paddr, size_t size);
/* Permanently set existing direct-map leaves to UC and return the same alias. */
int paging_direct_map_set_uc(uintptr_t paddr, size_t size,
	uintptr_t *out_vaddr);
/* Permanently remove both bootstrap direct-map aliases for userspace-owned MMIO. */
int paging_direct_map_quarantine_mmio(uintptr_t paddr, size_t size);
bool paging_direct_map_range_quarantined(uintptr_t paddr, size_t size);
bool paging_user_is_accessible(pgd_t *pgd, uintptr_t vaddr, uint32_t access);
bool paging_user_stack_check_range(pgd_t *pgd, uintptr_t vaddr, size_t size);

int paging_thread_kernel_stack_alloc(guarded_stack_mapping_t *out);
int paging_ist_stack_alloc(guarded_stack_mapping_t *out);
void paging_guarded_stack_release(guarded_stack_mapping_t *stack);
void paging_destroy_user_root(pgd_t *pgd);

#ifdef QEMU_INTEGRATION_TEST
/* 仅供 guest 集成测试验证多级页表分配失败的事务回滚。 */
void paging_test_fail_page_table_alloc_after(int32_t successful_allocations);
/* 已完成 mailbox ACK 的 remote shootdown 数；仅用于定向并发证据。 */
uint64_t paging_test_remote_shootdowns(void);
/* 已发布 mailbox request 的 remote target 数；与 ACK 计数配对验证。 */
uint64_t paging_test_remote_targets(void);
uint64_t paging_test_cooperative_services(void);
void paging_test_service_local_request(void);
#endif

extern uintptr_t g_kernel_pgd_paddr;
