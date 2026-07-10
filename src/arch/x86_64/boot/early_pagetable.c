#include <kernel/paging.h>

#include <efi/efi.h>

#include <mm/vmem.h>

#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <utils/debug.h>

#define EARLYPT_INIT_FLAG (PAGE_P | PAGE_RW)
#define PT_USEFUL_FLAGS (PAGE_P | PAGE_US | PAGE_WT | PAGE_CD)

typedef struct {
	uintptr_t base;
	uint64_t n4kpages;
	uint64_t flags;
	int page_shift;
} map_region_t;

static inline efi_status_t alloc_one_page(uintptr_t *out) {
	USING(g_efi_system_table->boot_services->allocate_pages, allocate_pages);

	return allocate_pages(EfiAllocateAnyPages, EfiLoaderData, 1, (void **)out);
}

static int region_append(map_region_t *out, int n, uintptr_t base, uint64_t n4kpages, uint64_t flags, int ps) {
	flags |= PAGE_RW;

	if(n > 0
		&& out[n - 1].base + out[n - 1].n4kpages * MEM_4K == base
		&& out[n - 1].flags == flags
		&& out[n - 1].page_shift == ps
	) {
		out[n - 1].n4kpages += n4kpages;
		return 0;
	}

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

		if(e & PAGE_PS) {
			uintptr_t base = paging_leaf_base(e, MEM_2MSHIFT);
			uint64_t flags = e & PT_USEFUL_FLAGS;
			uint64_t n4kpages = 1ull << 9;

			n += region_append(out, n, base, n4kpages, flags, MEM_2MSHIFT);
		} else {
			pte_t *pte = (pte_t *)(e & ~PAGE_FLAGMASK);
			n = collect_pte(pte, out, n);
		}
	}
	return n;
}

static int collect_pud(pud_t *pud, map_region_t *out, int n) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = pud[i];
		if(!(e & PAGE_P)) continue;

		if(e & PAGE_PS) {
			uintptr_t base = paging_leaf_base(e, MEM_1GSHIFT);
			uint64_t flags = e & PT_USEFUL_FLAGS;
			uint64_t n4kpages = 1ull << 18;

			if(out) n += region_append(out, n, base, n4kpages, flags, MEM_1GSHIFT);
		} else {
			pmd_t *pmd = (pmd_t *)(e & ~PAGE_FLAGMASK);
			n = collect_pmd(pmd, out, n);
		}
	}
	return n;
}

static int collect_p4d(p4d_t *p4d, map_region_t *out, int n) {
	for(int i = 0; i < 512; i++) {
		uint64_t e = p4d[i];
		if(!(e & PAGE_P)) continue;

		if(e & PAGE_PS) {
			uintptr_t base = paging_leaf_base(e, 39);
			uint64_t flags = e & PT_USEFUL_FLAGS;
			uint64_t n4kpages = 1ull << 27;

			n += region_append(out, n, base, n4kpages, flags, 39);
		} else {
			pud_t *pud = (pud_t *)(e & ~PAGE_FLAGMASK);
			n = collect_pud(pud, out, n);
		}
	}
	return n;
}

static int collect_map_regions(pgd_t *uefi_pgd, map_region_t *out) {
	if(paging_is_la57()) {
		if(!(uefi_pgd[0] & PAGE_P)) return 0;
		p4d_t *p4d = (p4d_t *)(uefi_pgd[0] & ~PAGE_FLAGMASK);
		return collect_p4d(p4d, out, 0);
	}

	if(!(uefi_pgd[0] & PAGE_P)) return 0;
	pud_t *pud = (pud_t *)(uefi_pgd[0] & ~PAGE_FLAGMASK);
	return collect_pud(pud, out, 0);
}

uintptr_t pagetable_prepare() {
	uintptr_t uefi_cr3;
	asm volatile("mov %%cr3, %0" : "=r"(uefi_cr3));
	pgd_t *uefi_pgd = (pgd_t *)uefi_cr3;

	map_region_t map_regions[256];
	int nr_regions = collect_map_regions(uefi_pgd, map_regions);

	if(nr_regions > 256) panic("early_pagetable: too many regions\n");

	uintptr_t max_phys = 0;

	for(int i = 0; i < nr_regions; i++) {
		map_region_t *r = &map_regions[i];

		uintptr_t end = r->base + (r->n4kpages << 12);
		if(end > max_phys) max_phys = end;
	}

	if(max_phys < 16 * MEM_1M) max_phys = 16 * MEM_1M;

	bool la57 = paging_is_la57();
	bool use_1gb = paging_pdpe1gb_usable();
	int ngb = math_roundup(max_phys, MEM_1G) >> MEM_1GSHIFT;

	printk("early_pagetable: max_phys=0x%lx la57=%d pdpe1gb=%d ngb=%d\n",
								max_phys,
								la57,
								use_1gb,
								ngb);

	uintptr_t pgd_phys, pud_phys;
	if(alloc_one_page(&pgd_phys) != 0)
		panic("early_pagetable: alloc PGD failed\n");
	if(alloc_one_page(&pud_phys) != 0)
		panic("early_pagetable: alloc PUD failed\n");

	memset((void *)pgd_phys, 0, MEM_4K);
	memset((void *)pud_phys, 0, MEM_4K);

	pgd_t *pgd = (pgd_t *)pgd_phys;
	pud_t *pud = (pud_t *)pud_phys;

	int npmd = use_1gb ? 0 : ngb;

	uintptr_t pmd_pages[npmd];
	for(int i = 0; i < npmd; i++) {
		if(alloc_one_page(&pmd_pages[i]) != 0)
			panic("early_pagetable: alloc PMD[%d] failed\n", i);
		memset((void *)pmd_pages[i], 0, MEM_4K);
	}

	for(int i = 0; i < ngb; i++) {
		uintptr_t paddr = (uintptr_t)i << MEM_1GSHIFT;

		if(use_1gb) {
			pud[i] = paddr | EARLYPT_INIT_FLAG | PAGE_PS;
		} else {
			pmd_t *pmd = (pmd_t *)pmd_pages[i];
			pud[i] = pmd_pages[i] | EARLYPT_INIT_FLAG;

			for(int j = 0; j < 512; j++)
				pmd[j] = (paddr + ((uintptr_t)j << MEM_2MSHIFT)) | EARLYPT_INIT_FLAG
								 | PAGE_PS;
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
