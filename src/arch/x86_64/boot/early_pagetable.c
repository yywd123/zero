/*
 * 早期页表构建
 *
 * 职责: 在内核刚启动且buddy尚未初始化之前 构建覆盖所有物理内存的页表
 *
 * 为什么先读 UEFI 页表:
 *   UEFI 固件已将当前可访问的物理内存映射为恒等映射（1:1 mapping）
 *   内核遍历 UEFI 页表中的现有映射,把它们转换为 higher-half 映射
 *   (物理地址 + vmem_higher_half_mask),保证跳转后仍能访问所有设备和内存
 *
 * 分页级支持:
 *   当前明确只支持 4 级分页（48-bit 虚拟地址）
 *   若固件以 LA57（5 级分页）启动,会在 boot 早期 panic
 *   代码中仍可见 LA57 分支,仅用于探测时的诊断输出
 *
 * 大页处理: 当前始终构造 PMD 级 2 MiB direct-map leaf，使每个 leaf 能独立继承
 *   firmware cache/NX 属性。PDPE1GB 只记录为机器能力，不用于 early direct map。
 *
 * 详见 doc/learning/boot-flow.md
 */
#include <kernel/paging.h>

#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <utils/debug.h>

#define MAX_MAP_REGIONS 256
#define AP_BOOTSTRAP_PAGES 2
#define BOOTSTRAP_PHYS_LIMIT (512ULL * MEM_1G)

uintptr_t g_direct_map_phys_limit;

static bool is_phys_addr_sane(uintptr_t addr) {
	if(addr & MEM_4KMASK) return false;
	if(!g_machine_conf.physical_address_bits
			|| (addr >> g_machine_conf.physical_address_bits)) return false;
	return true;
}

#define EARLYPT_INIT_FLAG (PAGE_P | PAGE_RW)
#define PT_USEFUL_FLAGS (PAGE_P | PAGE_US | PAGE_WT | PAGE_CD | PAGE_NX)

extern char _text[];
extern char _etext[];

typedef struct {
	uintptr_t base;
	uint64_t n4kpages;
	uint64_t flags;
	int page_shift;
} map_region_t;

static inline efi_status_t alloc_one_page(uintptr_t *out) {
	USING(g_efi_system_table->boot_services->allocate_pages, allocate_pages);
	*out = BOOTSTRAP_PHYS_LIMIT - 1;
	return allocate_pages(EfiAllocateMaxAddress, EfiLoaderData, 1,
		(void **)out);
}

static inline efi_status_t alloc_one_page_below_4g(uintptr_t *out) {
	USING(g_efi_system_table->boot_services->allocate_pages, allocate_pages);
	*out = UINT32_MAX;
	return allocate_pages(EfiAllocateMaxAddress, EfiLoaderData, 1,
		(void **)out);
}

static void reserve_ap_bootstrap_pages(void) {
	USING(g_efi_system_table->boot_services->allocate_pages, allocate_pages);
	uintptr_t base = AP_BOOTSTRAP_PADDR;
	efi_status_t ret = allocate_pages(EfiAllocateAddress, EfiLoaderData,
		AP_BOOTSTRAP_PAGES, (void **)&base);
	if(ret != 0 || base != AP_BOOTSTRAP_PADDR)
		panic("early_pagetable: cannot reserve AP bootstrap pages at 0x%x",
			AP_BOOTSTRAP_PADDR);
}

static int region_append(map_region_t *out, int n, uintptr_t base, uint64_t n4kpages, uint64_t flags, int ps) {
	flags |= PAGE_RW;

	if(!is_phys_addr_sane(base) || n4kpages == 0)
		return 0;

	if(n > 0
		&& out[n - 1].base + out[n - 1].n4kpages * MEM_4K == base
		&& out[n - 1].flags == flags
		&& out[n - 1].page_shift == ps
	) {
		out[n - 1].n4kpages += n4kpages;
		return 0;
	}

	if(n >= MAX_MAP_REGIONS)
		panic("early_pagetable: more than %d disjoint firmware mappings",
			MAX_MAP_REGIONS);

	out[n].base = base;
	out[n].n4kpages = n4kpages;
	out[n].flags = flags;
	out[n].page_shift = ps;
	return 1;
}

static int collect_pte(pte_t *pte, map_region_t *out, int n) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = pte[i];
		if(!(e & PAGE_P)) continue;

		uintptr_t base = e & ~PAGE_FLAGMASK;
		uint64_t flags = e & PT_USEFUL_FLAGS;

		n += region_append(out, n, base, 1, flags, MEM_4KSHIFT);
	}
	return n;
}

static int collect_pmd(pmd_t *pmd, map_region_t *out, int n) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = pmd[i];
		if(!(e & PAGE_P)) continue;

		uintptr_t table_phys = e & ~PAGE_FLAGMASK;

		if(e & PAGE_PS) {
			uintptr_t base = paging_leaf_base(e, MEM_2MSHIFT);
			if(!is_phys_addr_sane(base)) continue;
			uint64_t flags = e & PT_USEFUL_FLAGS;
			uint64_t n4kpages = 1ull << 9;

			n += region_append(out, n, base, n4kpages, flags, MEM_2MSHIFT);
		} else {
			if(!is_phys_addr_sane(table_phys)) continue;
			pte_t *pte = (pte_t *)table_phys;
			n = collect_pte(pte, out, n);
		}
	}
	return n;
}

static int collect_pud(pud_t *pud, map_region_t *out, int n) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = pud[i];
		if(!(e & PAGE_P)) continue;

		uintptr_t table_phys = e & ~PAGE_FLAGMASK;

		if(e & PAGE_PS) {
			uintptr_t base = paging_leaf_base(e, MEM_1GSHIFT);
			if(!is_phys_addr_sane(base)) continue;
			uint64_t flags = e & PT_USEFUL_FLAGS;
			uint64_t n4kpages = 1ull << 18;

			n += region_append(out, n, base, n4kpages, flags, MEM_1GSHIFT);
		} else {
			if(!is_phys_addr_sane(table_phys)) continue;
			pmd_t *pmd = (pmd_t *)table_phys;
			n = collect_pmd(pmd, out, n);
		}
	}
	return n;
}

static int collect_p4d(p4d_t *p4d, map_region_t *out, int n) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = p4d[i];
		if(!(e & PAGE_P)) continue;

		uintptr_t table_phys = e & ~PAGE_FLAGMASK;

		if(e & PAGE_PS) {
			uintptr_t base = paging_leaf_base(e, 39);
			if(!is_phys_addr_sane(base)) continue;
			uint64_t flags = e & PT_USEFUL_FLAGS;
			uint64_t n4kpages = 1ull << 27;

			n += region_append(out, n, base, n4kpages, flags, 39);
		} else {
			if(!is_phys_addr_sane(table_phys)) continue;
			pud_t *pud = (pud_t *)table_phys;
			n = collect_pud(pud, out, n);
		}
	}
	return n;
}

static int collect_map_regions(pgd_t *uefi_pgd, map_region_t *out) {
	if(paging_is_la57()) {
		if(!(uefi_pgd[0] & PAGE_P)) return 0;
		uintptr_t p4d_phys = uefi_pgd[0] & ~PAGE_FLAGMASK;
		if(!is_phys_addr_sane(p4d_phys)) return 0;
		p4d_t *p4d = (p4d_t *)p4d_phys;
		return collect_p4d(p4d, out, 0);
	}

	if(!(uefi_pgd[0] & PAGE_P)) return 0;
	uintptr_t pud_phys = uefi_pgd[0] & ~PAGE_FLAGMASK;
	if(!is_phys_addr_sane(pud_phys)) return 0;
	pud_t *pud = (pud_t *)pud_phys;
	return collect_pud(pud, out, 0);
}

static void validate_bootstrap_root_window(const pgd_t *uefi_pgd) {
	if(!uefi_pgd || !(uefi_pgd[0] & PAGE_P))
		panic("early_pagetable: firmware root[0] identity window is missing");
}

static uint64_t direct_map_leaf_flags(map_region_t *regions, int nr_regions,
	uintptr_t base) {
	uintptr_t end = base + MEM_2M;
	uint64_t cache_flags = 0;
	bool firmware_executable = false;
	for(int i = 0; i < nr_regions; i++) {
		uintptr_t region_end = regions[i].base
			+ regions[i].n4kpages * MEM_4K;
		if(region_end <= base || regions[i].base >= end) continue;
		if(regions[i].flags & PAGE_CD) cache_flags = PAGE_CD;
		else if((regions[i].flags & PAGE_WT) && !(cache_flags & PAGE_CD))
			cache_flags = PAGE_WT;
		if(!(regions[i].flags & PAGE_NX)) firmware_executable = true;
	}

	uint64_t flags = EARLYPT_INIT_FLAG | PAGE_PS | PAGE_NX | cache_flags;
	if(firmware_executable) flags &= ~PAGE_NX;
	uintptr_t text_begin = (uintptr_t)_text;
	uintptr_t text_end = (uintptr_t)_etext;
	if(text_begin < end && text_end > base) flags &= ~PAGE_NX;
	return flags;
}

uintptr_t pagetable_prepare() {
	reserve_ap_bootstrap_pages();
	uintptr_t uefi_cr3;
	asm volatile("mov %%cr3, %0" : "=r"(uefi_cr3));
	pgd_t *uefi_pgd = (pgd_t *)uefi_cr3;
	validate_bootstrap_root_window(uefi_pgd);

	map_region_t map_regions[MAX_MAP_REGIONS];
	int nr_regions = collect_map_regions(uefi_pgd, map_regions);
	if(nr_regions == 0)
		panic("early_pagetable: firmware root[0] contains no usable mappings");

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

	bool la57 = paging_is_la57();
	bool use_1gb = false; /* 属性粒度要求当前固定使用 2 MiB leaf。 */
	if(max_phys > BOOTSTRAP_PHYS_LIMIT)
		panic("early_pagetable: max physical address 0x%lx exceeds 512 GiB bootstrap window",
			max_phys);
	int ngb = math_roundup(max_phys, MEM_1G) >> MEM_1GSHIFT;
	if(ngb <= 0 || ngb > 512)
		panic("early_pagetable: invalid PUD entry count %d", ngb);
	g_direct_map_phys_limit = (uintptr_t)ngb << MEM_1GSHIFT;

	printk("early_pagetable: max_phys=0x%lx la57=%d pdpe1gb=%d ngb=%d\n",
								max_phys,
								la57,
								use_1gb,
								ngb);

	uintptr_t pgd_phys, pud_phys;
	if(alloc_one_page_below_4g(&pgd_phys) != 0)
		panic("early_pagetable: alloc PGD failed\n");
	if(alloc_one_page(&pud_phys) != 0)
		panic("early_pagetable: alloc PUD failed\n");

	memset((void *)pgd_phys, 0, MEM_4K);
	memset((void *)pud_phys, 0, MEM_4K);

	pgd_t *pgd = (pgd_t *)pgd_phys;
	pud_t *pud = (pud_t *)pud_phys;

	int npmd = ngb;

	uintptr_t pmd_pages[npmd];
	for(int i = 0; i < npmd; i++) {
		if(alloc_one_page(&pmd_pages[i]) != 0)
			panic("early_pagetable: alloc PMD[%d] failed\n", i);
		memset((void *)pmd_pages[i], 0, MEM_4K);
	}

	for(int i = 0; i < ngb; i++) {
		uintptr_t paddr = (uintptr_t)i << MEM_1GSHIFT;

		pmd_t *pmd = (pmd_t *)pmd_pages[i];
		pud[i] = pmd_pages[i] | EARLYPT_INIT_FLAG;

		for(int j = 0; j < 512; j++) {
			uintptr_t leaf = paddr + ((uintptr_t)j << MEM_2MSHIFT);
			pmd[j] = leaf | direct_map_leaf_flags(map_regions, nr_regions, leaf);
		}
	}

	if(la57) {
		uintptr_t p4d_phys;
		if(alloc_one_page(&p4d_phys) != 0)
			panic("early_pagetable: alloc P4D failed\n");
		memset((void *)p4d_phys, 0, MEM_4K);

		pgd_t *p4d = (pgd_t *)p4d_phys;
		p4d[0] = pud_phys | EARLYPT_INIT_FLAG;

		pgd[0] = p4d_phys | EARLYPT_INIT_FLAG;
		pgd[256] = p4d_phys | EARLYPT_INIT_FLAG;
	} else {
		pgd[0] = pud_phys | EARLYPT_INIT_FLAG;
		pgd[256] = pud_phys | EARLYPT_INIT_FLAG;
	}

	return pgd_phys;
}
