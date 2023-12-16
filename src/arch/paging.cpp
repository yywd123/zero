#include <zero/arch/paging.hpp>
#include <zero/arch/asmHelper.hpp>

#include <zero/mm/pageAllocator.hpp>

#include <cpuid.h>

#include <utils/logger.hpp>

using namespace zero::Memory;

namespace zero::Arch::Paging {

static bool is5LevelPagingSupport = false;
static uint8_t physicalAddressBits = 0;
static uint8_t virtualAddressBits = 0;

//  支持5级分页就是pml5 不然是pml4
static void *pageMapLevelMax = nullptr;

void *
getPageLevelMax() {
	return pageMapLevelMax;
}

uint64_t
getCanonicalAddressMask() {
	return is5LevelPagingSupport ? 0x1ffffffffffffff : 0xffffffffffff;
}

//	传入的index等于地址>>PAGE_2MSHIFT了
uint64_t *
getPageDirectory(uint32_t index) {
	index = ((index << PAGE_2MSHIFT) & getCanonicalAddressMask()) >> PAGE_2MSHIFT;
	//	判断index是否超出界限
	if(index >> (is5LevelPagingSupport ? 36 : 27)) {
		return nullptr;
	}

	uint64_t *pageMap = (uint64_t *)pageMapLevelMax;
	uint64_t *pml4e = nullptr;

	if(is5LevelPagingSupport) {
		pml4e = (uint64_t *)(pageMap[index >> 27] & PT_ADDRMASK);					 //	此时获取的还是pml5e(指向pml4)
		pml4e = (uint64_t *)(pml4e[(index >> 18) & 0x1ff] & PT_ADDRMASK);	 //	在pml4中取得pml4e
	} else {
		pml4e = (uint64_t *)(pageMap[index >> 18] & PT_ADDRMASK);
	}

	uint64_t *pdp = (uint64_t *)(pml4e[(index >> 9) & 0x1ff] & PT_ADDRMASK);	//	在pml4e中取得pdp
	return &pdp[index & 0x1ff];																								//	在pdp中取得pd
}

void initialize() {
	uint32_t tmp;
	uint32_t eax, ecx;
	__cpuid(0x7, tmp, tmp, ecx, tmp);

	is5LevelPagingSupport = (ecx & BIT(16)) != 0;
	virtualAddressBits = is5LevelPagingSupport ? 57 : 48;

	__cpuid(0x80000000, eax, tmp, tmp, tmp);
	if(eax >= 0x80000008) {
		__cpuid(0x80000008, eax, tmp, tmp, tmp);
		physicalAddressBits = (uint8_t)eax;
	} else
		physicalAddressBits = 36;

	uint32_t pml5EntryCount = is5LevelPagingSupport ? 512 : 1;

	/*
		页目录数量: 0x40000	=	512个页目录指针 每个指针包含512个页目录
		末尾的+1是用来装512个pml4e或者pml5e
	 */
	pageMapLevelMax = PageAllocator::alloc4KPages(0x40000 * pml5EntryCount + 1);

	uintptr_t pageTableAddress = (uintptr_t)pageMapLevelMax;

	uint64_t *pml5Entry = nullptr;
	uint64_t *pml4Entry = nullptr;
	uint64_t *pdpEntry = nullptr;
	uint64_t *pdEntry = nullptr;
	uintptr_t pageAddress = 0;

	if(is5LevelPagingSupport) {
		pml5Entry = (uint64_t *)pageTableAddress;
		pageTableAddress += PAGE_4K;
	}

	__iter(pml5eIndex, pml5EntryCount) {
		pml4Entry = (uint64_t *)pageTableAddress;
		pageTableAddress += PAGE_4K;

		if(is5LevelPagingSupport) {
			*pml5Entry++ = (uint64_t)pml4Entry | PAGE_P | PAGE_RW;
		}

		__iter(pml4eIndex, 512) {
			pdpEntry = (uint64_t *)pageTableAddress;
			pageTableAddress += PAGE_4K;

			*pml4Entry++ = (uint64_t)pdpEntry | PAGE_P | PAGE_RW;

			__iter(pdpeIndex, 512) {
				pdEntry = (uint64_t *)pageTableAddress;
				pageTableAddress += PAGE_4K;

				*pdpEntry++ = (uint64_t)pdEntry | PAGE_P | PAGE_RW;

				__iter(pdeIndex, 512) {
					*pdEntry++ = (uint64_t)pageAddress | PAGE_P | PAGE_RW | BIT(7);
					pageAddress += PAGE_2M;
				}
			}
		}
	}

	ASM("movq %0, %%cr3" ::"r"(pageMapLevelMax));
}

void map4KPage(uintptr_t paddr, uintptr_t vaddr, uint64_t flags) {
	uint64_t *pdEntry = getPageDirectory(vaddr >> PAGE_2MSHIFT);

	uint64_t *ptEntry = nullptr;
	uint16_t ptIndex = (vaddr >> PAGE_4KSHIFT) & 0x1ff;

	//	判断是否要拆分2m页为4k页
	if(checkFlag(*pdEntry, BIT(7))) {
		uintptr_t pageAddress = *pdEntry & PT_ADDRMASK;
		ptEntry = (uint64_t *)PageAllocator::alloc4KPages(1);

		_iter(512) {
			ptEntry[i] = pageAddress | PAGE_P | PAGE_RW | BIT(7);
			pageAddress += PAGE_4K;
		}
		*pdEntry = (uint64_t)ptEntry | (*pdEntry & ~(PT_ADDRMASK | BIT(7)));
	}

	ptEntry = (uint64_t *)(*pdEntry & PT_ADDRMASK);
	ptEntry[ptIndex] = paddr | flags;

	AsmHelper::invlpg(vaddr);
}

void map2MPages(uintptr_t paddr, uintptr_t vaddr, uint64_t flags, uint64_t count) {
	uint64_t *pdEntry = nullptr;

	_iter(count) {
		pdEntry = getPageDirectory((vaddr >> PAGE_2MSHIFT) + i);
		SHOWVAL(pdEntry);
		if(checkFlag(*pdEntry, BIT(7))) {
			*pdEntry = paddr | flags | BIT(7);
			paddr += PAGE_2M;
			AsmHelper::invlpg(vaddr + (i << PAGE_2MSHIFT));
		} else {
			uint64_t *ptEntry = (uint64_t *)(*pdEntry & PT_ADDRMASK);
			__iter(j, 512) {
				ptEntry[j] = paddr | flags | BIT(7);
				paddr += PAGE_4K;
				AsmHelper::invlpg(vaddr + (i << PAGE_2MSHIFT) + (j << PAGE_4KSHIFT));
			}
		}
	}
}

//	TODO	优化这个函数
bool mmap(uintptr_t paddr, uintptr_t vaddr, uint64_t flags, uint64_t count) {
	//	检查地址是否规范且4kb对齐,和pageCount是否==0
	if(!isAddressCanonical(paddr) || !isAddressCanonical(vaddr) || (paddr & PAGE_4KMASK) || (vaddr & PAGE_4KMASK) || count == 0) return false;
	vaddr &= getCanonicalAddressMask();

	//	检查是否超过限制
	uint32_t pdeIndex = vaddr >> PAGE_2MSHIFT;
	if((pdeIndex + __divceil(count, 512)) >> (virtualAddressBits - 21)) return false;

	flags &= ~PT_ADDRMASK;

	while(count) {
		if(count >= 512 && ((paddr & PAGE_2MMASK) == 0 || (vaddr & PAGE_2MMASK) == 0)) {
			uint64_t count2m = count / 512;
			map2MPages(paddr, vaddr, flags, count2m);
			count2m *= PAGE_2M;
			paddr += count2m;
			vaddr += count2m;
			count &= 0x1ff;
		} else {
			map4KPage(paddr, vaddr, flags);
			paddr += PAGE_4K;
			vaddr += PAGE_4K;
			--count;
		}
	}

	return true;
}

bool munmap(uintptr_t vaddr, uint64_t count) {
	return mmap(vaddr, vaddr, (vaddr >> physicalAddressBits) ? 0 : PAGE_P | PAGE_RW, count);
}

}	 // namespace zero::Arch::Paging