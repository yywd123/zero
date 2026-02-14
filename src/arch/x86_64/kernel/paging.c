#include <kernel/paging.h>

#include <mm/buddy.h>

#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <utils/debug.h>

#include <drv/serial.h>

#define KERNEL_PGD_ADDR (vmem_higher_half(0x8000))

//	让内核页表的恒等映射失效 并让内核页表映射范围与实际一致
//	我们在内核入口(efi_entry.S)处总是恒等映射0~512gb
void paging_kpgd_clean_and_fit() {
	pgd_t *kpgd = (pgd_t *)KERNEL_PGD_ADDR;

	//	让内核页表的恒等映射失效
	pgd_t *identmap = paging_pgd_offset(kpgd, 0);
	*identmap = 0;

	//	对高半端内核空间映射调整大小
	pgd_t *hh_pgd = paging_pgd_offset(kpgd, vmem_higher_half(0));
	p4d_t *hh_p4d =
			paging_p4d_offset(paging_pgd_to_p4d(hh_pgd), vmem_higher_half(0));
	const int pages_per_gb = 1024 * 1024 * 1024 / MEM_4K;
	int gb_count = math_roundup(__mem_map_nentries, pages_per_gb) / pages_per_gb;

	for(int i = 0; i < 256 && gb_count > 0; ++i) {
		//	每个已创建的p4d总是包含512gb 判断下我们需不需要创建下一个
		if(__unlikely(hh_p4d[i] & PAGE_P)) {
			if(gb_count <= 512) break;

			gb_count -= 512;
			continue;
		}

		//	创建全部包含1gb大页的p4d
		page_t *pud_page = buddy_alloc(ZONE_NORMAL, 0);
		if(!pud_page) {
			panic("paging_kpgd_clean_and_fit: unable to alloc page for new PUD");
		}

		pud_t *pud = (pud_t *)vmem_higher_half_from_page(pud_page);
		memset(pud, 0, MEM_4K);
		hh_p4d[i] = pmem_paddr_from_page(pud_page) | PAGE_P;

		for(int j = 0; j < 512 && gb_count > 0; ++j) {
			pud[j] = ((((uintptr_t)i << 9) + j) << 30) | PAGE_P | PAGE_RW | PAGE_PS;
			--gb_count;
		}
	}
}

pgd_t *paging_get_kpgd() {
	return (pgd_t *)KERNEL_PGD_ADDR;
}