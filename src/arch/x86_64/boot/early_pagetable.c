/*
 * 早期页表构建
 *
 * 职责: 在内核刚启动且buddy尚未初始化之前,按固件实际 present mapping
 *   构建稀疏 direct map；未被固件映射的物理洞保持 not-present。
 *
 * 为什么先读 UEFI 页表:
 *   UEFI 固件已将当前可访问的物理内存映射为恒等映射（1:1 mapping）
 *   内核遍历 UEFI 页表中的现有映射,把它们转换为 higher-half 映射
 *   (物理地址 + vmem_higher_half_mask),保证跳转后仍能访问所有设备和内存
 *
 * 分页级支持:
 *   当前明确只支持 4 级分页（48-bit 虚拟地址）。若固件以 LA57
 *   启动，会在进入本文件前明确 panic；这里不保留未验证的五级骨架。
 *
 * 大页处理: 完整 present 且属性一致的 2 MiB 范围使用 PMD leaf；部分覆盖或属性
 *   不一致的范围下钻为 4 KiB PTE。PDPE1GB 只记录为机器能力，不用于 early map。
 *
 * 详见 doc/learning/boot-flow.md
 */
#include <kernel/paging.h>
#include <boot/environment.h>

#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <kernel/panic.h>

#define MAP_REGION_CAPACITY 512
#define BOOTSTRAP_PHYS_LIMIT (512ULL * MEM_1G)

uintptr_t g_direct_map_phys_limit;

static bool is_phys_addr_sane(uintptr_t addr) {
	if(addr & MEM_4KMASK) return false;
	if(!g_machine_conf.physical_address_bits
			|| (addr >> g_machine_conf.physical_address_bits)) return false;
	return true;
}

#define EARLYPT_INIT_FLAG (PAGE_P | PAGE_RW)
#define PAGE_PAT_4K PAGE_PS
#define DIRECT_MAP_SOURCE_PAT BIT(6)
#define DIRECT_MAP_SOURCE_FLAGS \
	(PAGE_WT | PAGE_CD | PAGE_NX | DIRECT_MAP_SOURCE_PAT)

extern char _text[];
extern char _etext[];

typedef struct {
	uintptr_t base;
	uint64_t n4kpages;
	uint64_t flags;
} map_region_t;

typedef struct {
	map_region_t map_regions[MAP_REGION_CAPACITY];
	boot_mapping_range_t mapping_ranges[MAP_REGION_CAPACITY];
} early_pagetable_workspace_t;

static early_pagetable_workspace_t g_early_pagetable_workspace;

typedef struct early_page_table_context {
	const boot_page_allocator_ops_t *allocator;
	void *allocator_private;
} early_page_table_context_t;

static int alloc_one_page(early_page_table_context_t *context,
		uintptr_t *out) {
	return context->allocator->allocate_below(context->allocator_private,
		BOOTSTRAP_PHYS_LIMIT - 1, 1, BOOT_RESOURCE_PAGE_TABLE,
		BOOT_RESOURCE_NEVER_RECLAIM, out);
}

static int alloc_one_page_below_4g(early_page_table_context_t *context,
		uintptr_t *out) {
	return context->allocator->allocate_below(context->allocator_private,
		UINT32_MAX, 1, BOOT_RESOURCE_PAGE_TABLE,
		BOOT_RESOURCE_NEVER_RECLAIM, out);
}

static void reserve_ap_bootstrap_pages(early_page_table_context_t *context) {
	int ret = context->allocator->allocate_at(context->allocator_private,
		AP_BOOTSTRAP_PADDR, 1, BOOT_RESOURCE_AP_TRAMPOLINE,
		BOOT_RESOURCE_AFTER_AP_STARTUP);
	if(ret == 0)
		ret = context->allocator->allocate_at(context->allocator_private,
			AP_BOOTSTRAP_PADDR + MEM_4K, 1, BOOT_RESOURCE_AP_PARAMETER,
			BOOT_RESOURCE_AFTER_AP_STARTUP);
	if(ret != 0)
		panic("early_pagetable: cannot reserve AP bootstrap pages at 0x%x",
			AP_BOOTSTRAP_PADDR);
}

static uint64_t source_leaf_flags(uint64_t entry, uint64_t pat_flag,
		bool ancestor_nx) {
	uint64_t flags = entry & (PAGE_WT | PAGE_CD);
	if(entry & pat_flag) flags |= DIRECT_MAP_SOURCE_PAT;
	if(ancestor_nx || (entry & PAGE_NX)) flags |= PAGE_NX;
	return flags;
}

static int region_append(map_region_t *out, int n, uintptr_t base,
		uint64_t n4kpages, uint64_t flags) {
	if(!is_phys_addr_sane(base) || n4kpages == 0)
		return 0;
	flags &= DIRECT_MAP_SOURCE_FLAGS;

	if(n > 0 && out[n - 1].n4kpages
			<= (UINTPTR_MAX - out[n - 1].base) / MEM_4K
			&& out[n - 1].base + out[n - 1].n4kpages * MEM_4K == base
			&& out[n - 1].flags == flags) {
		if(out[n - 1].n4kpages > UINT64_MAX - n4kpages)
			panic("early_pagetable: firmware mapping page count overflow");
		out[n - 1].n4kpages += n4kpages;
		return 0;
	}

	if(n >= MAP_REGION_CAPACITY)
		return -E2BIG;

	out[n].base = base;
	out[n].n4kpages = n4kpages;
	out[n].flags = flags;
	return 1;
}

static int collect_pte(pte_t *pte, map_region_t *out, int n,
		uintptr_t virtual_base, bool ancestor_nx) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = pte[i];
		if(!(e & PAGE_P)) continue;

		uintptr_t base;
		if(!paging_entry_phys_addr(e, MEM_4K, false, &base))
			return -ENOTSUP;
		if(base != virtual_base + ((uintptr_t)i << PTE_SHIFT))
			panic("early_pagetable: non-identity 4 KiB mapping at 0x%lx", base);
		uint64_t flags = source_leaf_flags(e, PAGE_PAT_4K, ancestor_nx);

		int appended = region_append(out, n, base, 1, flags);
		if(appended < 0) return appended;
		n += appended;
	}
	return n;
}

static int collect_pmd(pmd_t *pmd, map_region_t *out, int n,
		uintptr_t virtual_base, bool ancestor_nx) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = pmd[i];
		if(!(e & PAGE_P)) continue;

		bool entry_nx = ancestor_nx || (e & PAGE_NX);

		if(e & PAGE_PS) {
			uintptr_t base;
			if(!paging_entry_phys_addr(e, MEM_2M, true, &base))
				return -ENOTSUP;
			if(base != virtual_base + ((uintptr_t)i << PMD_SHIFT))
				panic("early_pagetable: non-identity 2 MiB mapping at 0x%lx", base);
			uint64_t flags = source_leaf_flags(e, PAGE_PAT_LARGE,
				ancestor_nx);
			uint64_t n4kpages = 1ull << 9;

			int appended = region_append(out, n, base, n4kpages, flags);
			if(appended < 0) return appended;
			n += appended;
		} else {
			uintptr_t table_phys;
			if(!paging_entry_phys_addr(e, MEM_4K, false, &table_phys))
				return -ENOTSUP;
			pte_t *pte = (pte_t *)table_phys;
			n = collect_pte(pte, out, n,
				virtual_base + ((uintptr_t)i << PMD_SHIFT), entry_nx);
			if(n < 0) return n;
		}
	}
	return n;
}

static int collect_pud(pud_t *pud, map_region_t *out, int n,
		uintptr_t virtual_base, bool ancestor_nx) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = pud[i];
		if(!(e & PAGE_P)) continue;

		bool entry_nx = ancestor_nx || (e & PAGE_NX);

		if(e & PAGE_PS) {
			uintptr_t base;
			if(!paging_entry_phys_addr(e, MEM_1G, true, &base))
				return -ENOTSUP;
			if(base != virtual_base + ((uintptr_t)i << PUD_SHIFT))
				panic("early_pagetable: non-identity 1 GiB mapping at 0x%lx", base);
			uint64_t flags = source_leaf_flags(e, PAGE_PAT_LARGE,
				ancestor_nx);
			uint64_t n4kpages = 1ull << 18;

			int appended = region_append(out, n, base, n4kpages, flags);
			if(appended < 0) return appended;
			n += appended;
		} else {
			uintptr_t table_phys;
			if(!paging_entry_phys_addr(e, MEM_4K, false, &table_phys))
				return -ENOTSUP;
			pmd_t *pmd = (pmd_t *)table_phys;
			n = collect_pmd(pmd, out, n,
				virtual_base + ((uintptr_t)i << PUD_SHIFT), entry_nx);
			if(n < 0) return n;
		}
	}
	return n;
}

static int collect_map_regions(pgd_t *uefi_pgd, map_region_t *out) {
	if(!(uefi_pgd[0] & PAGE_P)) return 0;
	uintptr_t pud_phys;
	if(!paging_entry_phys_addr(uefi_pgd[0], MEM_4K, false, &pud_phys))
		return -ENOTSUP;
	pud_t *pud = (pud_t *)pud_phys;
	return collect_pud(pud, out, 0, 0, (uefi_pgd[0] & PAGE_NX) != 0);
}

static size_t collect_mapping_ranges(const map_region_t *regions,
		int nr_regions, boot_mapping_range_t *out) {
	size_t nr_ranges = 0;
	for(int i = 0; i < nr_regions; ++i) {
		const map_region_t *region = &regions[i];
		if(nr_ranges != 0) {
			boot_mapping_range_t *previous = &out[nr_ranges - 1];
			uintptr_t previous_end = previous->physical_start
				+ previous->page_count * MEM_4K;
			if(previous_end == region->base) {
				if(previous->page_count > UINT64_MAX - region->n4kpages)
					panic("early_pagetable: mapping membership page count overflow");
				previous->page_count += region->n4kpages;
				continue;
			}
		}
		if(nr_ranges >= MAP_REGION_CAPACITY)
			panic("early_pagetable: more than %d mapping membership ranges",
				MAP_REGION_CAPACITY);
		out[nr_ranges++] = (boot_mapping_range_t) {
			.physical_start = region->base,
			.page_count = region->n4kpages,
		};
	}
	return nr_ranges;
}

static void validate_bootstrap_root_window(const pgd_t *uefi_pgd) {
	if(!uefi_pgd || !(uefi_pgd[0] & PAGE_P))
		panic("early_pagetable: firmware root[0] identity window is missing");
}

static uint64_t direct_map_leaf_flags(uint64_t source_flags, bool large) {
	uint64_t flags = EARLYPT_INIT_FLAG | PAGE_NX
		| (source_flags & (PAGE_CD | PAGE_WT));
	if(!(source_flags & PAGE_NX)) flags &= ~PAGE_NX;
	if(source_flags & DIRECT_MAP_SOURCE_PAT)
		flags |= large ? PAGE_PAT_LARGE : PAGE_PAT_4K;
	return flags;
}

static bool direct_map_page_flags(map_region_t *regions, int nr_regions,
		uintptr_t base, uint64_t *out_flags) {
	uint64_t source_flags = 0;
	bool present = false;
	for(int i = 0; i < nr_regions; i++) {
		uintptr_t region_end = regions[i].base
			+ regions[i].n4kpages * MEM_4K;
		if(base < regions[i].base || base >= region_end) continue;
		source_flags = regions[i].flags;
		present = true;
		break;
	}
	if(!present) return false;

	uint64_t flags = direct_map_leaf_flags(source_flags, false);
	uintptr_t text_begin = (uintptr_t)_text;
	uintptr_t text_end = (uintptr_t)_etext;
	if(text_begin < base + MEM_4K && text_end > base) flags &= ~PAGE_NX;
	*out_flags = flags;
	return true;
}

static bool direct_map_range_present(map_region_t *regions, int nr_regions,
		uintptr_t base, uintptr_t size) {
	if(size == 0 || base > UINTPTR_MAX - size) return false;
	uintptr_t end = base + size;
	for(int i = 0; i < nr_regions; i++) {
		uintptr_t region_end = regions[i].base
			+ regions[i].n4kpages * MEM_4K;
		if(base < region_end && end > regions[i].base) return true;
	}
	return false;
}

static bool direct_map_2m_leaf(map_region_t *regions, int nr_regions,
		uintptr_t base, uint64_t *out_entry) {
	uintptr_t end = base + MEM_2M;
	uintptr_t text_begin = (uintptr_t)_text;
	uintptr_t text_end = (uintptr_t)_etext;
	for(int i = 0; i < nr_regions; i++) {
		uintptr_t region_end = regions[i].base
			+ regions[i].n4kpages * MEM_4K;
		if(base < regions[i].base || base >= region_end) continue;
		if(end <= region_end && !(text_begin < end && text_end > base)) {
			uint64_t flags = direct_map_leaf_flags(regions[i].flags, true);
			*out_entry = base | flags | PAGE_PS;
			return true;
		}
		break;
	}

	uint64_t common_flags = 0;
	for(size_t i = 0; i < PAGE_TABLE_ENTRIES; i++) {
		uint64_t flags;
		if(!direct_map_page_flags(regions, nr_regions,
				base + i * MEM_4K, &flags))
			return false;
		if(i == 0) common_flags = flags;
		else if(flags != common_flags) return false;
	}
	uint64_t large_flags = common_flags & ~PAGE_PAT_4K;
	if(common_flags & PAGE_PAT_4K) large_flags |= PAGE_PAT_LARGE;
	*out_entry = base | large_flags | PAGE_PS;
	return true;
}

static pte_t *direct_map_pte_page(early_page_table_context_t *context,
		map_region_t *regions, int nr_regions, uintptr_t base) {
	uintptr_t pte_phys;
	if(alloc_one_page(context, &pte_phys) != 0)
		panic("early_pagetable: alloc direct-map PTE failed");
	pte_t *pte = (pte_t *)pte_phys;
	memset(pte, 0, MEM_4K);
	bool populated = false;
	for(size_t i = 0; i < PAGE_TABLE_ENTRIES; i++) {
		uintptr_t page = base + i * MEM_4K;
		uint64_t flags;
		if(!direct_map_page_flags(regions, nr_regions, page, &flags)) continue;
		pte[i] = page | flags;
		populated = true;
	}
	if(!populated)
		panic("early_pagetable: allocated empty direct-map PTE");
	return pte;
}

uintptr_t pagetable_prepare(const boot_page_allocator_ops_t *allocator,
		void *allocator_private) {
	if(!allocator || !allocator->allocate_below || !allocator->allocate_at)
		panic("early_pagetable: bootstrap page allocator is unavailable");
	early_page_table_context_t context = {
		.allocator = allocator,
		.allocator_private = allocator_private,
	};
	reserve_ap_bootstrap_pages(&context);
	uintptr_t uefi_cr3;
	asm volatile("mov %%cr3, %0" : "=r"(uefi_cr3));
	pgd_t *uefi_pgd = (pgd_t *)uefi_cr3;
	validate_bootstrap_root_window(uefi_pgd);

	map_region_t *map_regions = g_early_pagetable_workspace.map_regions;
	int nr_regions = collect_map_regions(uefi_pgd, map_regions);
	if(nr_regions <= 0)
		panic("early_pagetable: firmware root[0] mapping projection failed error=%d",
			nr_regions);

	uintptr_t max_phys = 0;

	for(int i = 0; i < nr_regions; i++) {
		map_region_t *r = &map_regions[i];

		if(r->n4kpages > (UINTPTR_MAX - r->base) / MEM_4K)
			panic("early_pagetable: mapping end overflows base=%p pages=%lu",
				(void *)r->base, r->n4kpages);
		uintptr_t end = r->base + r->n4kpages * MEM_4K;
		if(end > max_phys) max_phys = end;
	}

	if(max_phys < 16 * MEM_1M) max_phys = 16 * MEM_1M;

	bool use_1gb = false; /* 属性粒度要求当前固定使用 2 MiB leaf。 */
	if(max_phys > BOOTSTRAP_PHYS_LIMIT)
		panic("early_pagetable: max physical address 0x%lx exceeds 512 GiB bootstrap window",
			max_phys);
	int ngb = math_roundup(max_phys, MEM_1G) >> MEM_1GSHIFT;
	if(ngb <= 0 || ngb > 512)
		panic("early_pagetable: invalid PUD entry count %d", ngb);
	g_direct_map_phys_limit = (uintptr_t)ngb << MEM_1GSHIFT;

	printk("early_pagetable: max_phys=0x%lx pdpe1gb=%d ngb=%d\n",
								max_phys,
								use_1gb,
								ngb);

	uintptr_t pgd_phys, pud_phys;
	if(alloc_one_page_below_4g(&context, &pgd_phys) != 0)
		panic("early_pagetable: alloc PGD failed\n");
	if(alloc_one_page(&context, &pud_phys) != 0)
		panic("early_pagetable: alloc PUD failed\n");

	memset((void *)pgd_phys, 0, MEM_4K);
	memset((void *)pud_phys, 0, MEM_4K);

	pgd_t *pgd = (pgd_t *)pgd_phys;
	pud_t *pud = (pud_t *)pud_phys;

	for(int i = 0; i < ngb; i++) {
		uintptr_t paddr = (uintptr_t)i << MEM_1GSHIFT;
		if(!direct_map_range_present(map_regions, nr_regions, paddr, MEM_1G))
			continue;

		uintptr_t pmd_phys;
		if(alloc_one_page(&context, &pmd_phys) != 0)
			panic("early_pagetable: alloc PMD[%d] failed\n", i);
		memset((void *)pmd_phys, 0, MEM_4K);
		pmd_t *pmd = (pmd_t *)pmd_phys;
		pud[i] = pmd_phys | EARLYPT_INIT_FLAG;

		for(int j = 0; j < 512; j++) {
			uintptr_t leaf = paddr + ((uintptr_t)j << MEM_2MSHIFT);
			if(!direct_map_range_present(map_regions, nr_regions, leaf, MEM_2M))
				continue;
			uint64_t leaf_entry;
			if(direct_map_2m_leaf(map_regions, nr_regions, leaf, &leaf_entry)) {
				pmd[j] = leaf_entry;
				continue;
			}
			pte_t *pte = direct_map_pte_page(&context, map_regions,
				nr_regions, leaf);
			pmd[j] = (uintptr_t)pte | EARLYPT_INIT_FLAG;
		}
	}
	boot_mapping_range_t *mapping_ranges =
		g_early_pagetable_workspace.mapping_ranges;
	size_t nr_mapping_ranges = collect_mapping_ranges(map_regions, nr_regions,
		mapping_ranges);
	if(boot_env_publish_bootstrap_mapping(mapping_ranges,
			nr_mapping_ranges) != 0)
		panic("early_pagetable: cannot publish mapping membership");

	pgd[0] = pud_phys | EARLYPT_INIT_FLAG;
	pgd[256] = pud_phys | EARLYPT_INIT_FLAG;

	return pgd_phys;
}

#ifdef ZERO_HOST_TEST
size_t early_pagetable_test_collect(pgd_t *pgd,
		early_pagetable_test_region_t *out_regions, size_t region_capacity,
		early_pagetable_test_range_t *out_ranges, size_t range_capacity,
		size_t *out_mapping_range_count, uint8_t physical_address_bits) {
	uint8_t saved_physical_bits = g_machine_conf.physical_address_bits;
	g_machine_conf.physical_address_bits = physical_address_bits;
	map_region_t *regions = g_early_pagetable_workspace.map_regions;
	int nr_regions = collect_map_regions(pgd, regions);
	if(nr_regions < 0 || (size_t)nr_regions > region_capacity) {
		g_machine_conf.physical_address_bits = saved_physical_bits;
		return SIZE_MAX;
	}
	for(int i = 0; i < nr_regions; ++i) {
		uint8_t cache_selector = 0;
		if(regions[i].flags & PAGE_WT) cache_selector |= 1;
		if(regions[i].flags & PAGE_CD) cache_selector |= 2;
		if(regions[i].flags & DIRECT_MAP_SOURCE_PAT) cache_selector |= 4;
		out_regions[i] = (early_pagetable_test_region_t) {
			.base = regions[i].base,
			.page_count = regions[i].n4kpages,
			.cache_selector = cache_selector,
			.no_execute = (regions[i].flags & PAGE_NX) != 0,
		};
	}
	size_t range_count = collect_mapping_ranges(regions, nr_regions,
		g_early_pagetable_workspace.mapping_ranges);
	if(range_count > range_capacity) {
		g_machine_conf.physical_address_bits = saved_physical_bits;
		return SIZE_MAX;
	}
	for(size_t i = 0; i < range_count; ++i) {
		out_ranges[i] = (early_pagetable_test_range_t) {
			.physical_start = g_early_pagetable_workspace.mapping_ranges[i]
				.physical_start,
			.page_count = g_early_pagetable_workspace.mapping_ranges[i].page_count,
		};
	}
	if(out_mapping_range_count)
		*out_mapping_range_count = range_count;
	g_machine_conf.physical_address_bits = saved_physical_bits;
	return (size_t)nr_regions;
}

uint64_t early_pagetable_test_leaf_flags(uint8_t cache_selector,
		bool no_execute, bool large) {
	uint64_t source_flags = 0;
	if(cache_selector & 1) source_flags |= PAGE_WT;
	if(cache_selector & 2) source_flags |= PAGE_CD;
	if(cache_selector & 4) source_flags |= DIRECT_MAP_SOURCE_PAT;
	if(no_execute) source_flags |= PAGE_NX;
	return direct_map_leaf_flags(source_flags, large);
}

bool early_pagetable_test_2m_leaf(uint8_t cache_selector, bool no_execute,
		bool split_attributes, uint64_t *out_entry) {
	uint64_t flags = 0;
	if(cache_selector & 1) flags |= PAGE_WT;
	if(cache_selector & 2) flags |= PAGE_CD;
	if(cache_selector & 4) flags |= DIRECT_MAP_SOURCE_PAT;
	if(no_execute) flags |= PAGE_NX;
	map_region_t regions[2] = {
		{ .base = 0, .n4kpages = split_attributes ? 256 : 512,
			.flags = flags },
	};
	int nr_regions = 1;
	if(split_attributes) {
		regions[1] = (map_region_t) {
			.base = 256 * MEM_4K,
			.n4kpages = 256,
			.flags = flags ^ PAGE_WT,
		};
		nr_regions = 2;
	}
	return direct_map_2m_leaf(regions, nr_regions, 0, out_entry);
}
#endif
