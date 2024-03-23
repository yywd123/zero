#include <zero/arch/paging.hpp>
#include <zero/arch/asm_helpers.hpp>

#include <zero/mm/page_allocator.hpp>

#include <cpuid.h>

using namespace zero::Memory;

namespace zero::Arch::Paging {

static bool is5LevelPagingSupport = false;
static uint8_t physicalAddressBits = 0;
static uint8_t virtualAddressBits = 0;

//  支持5级分页就是pml5 不然是pml4
static void *pageTable = nullptr;

void *getPageTable() {
	return pageTable;
}

void setPageTable(void *table) {
	pageTable = table;
}

void loadPageTable() {
	ASM("movq %0, %%cr3" ::"r"(pageTable));
}

uint64_t getCanonicalAddressMask() {
	return is5LevelPagingSupport ? 0x1ffffffffffffff : 0xffffffffffff;
}

//	传入的index等于地址>>PAGE_2MSHIFT了
uint64_t *getPageDirectory(uint64_t index) {
	index = ((index << PAGE_2MSHIFT) & getCanonicalAddressMask()) >> PAGE_2MSHIFT;
	//	判断index是否超出界限
	if(index >> (is5LevelPagingSupport ? 36 : 27)) {
		return nullptr;
	}

	uint64_t *pageMap = (uint64_t *)pageTable;
	uint64_t *pml4e = nullptr;

	if(is5LevelPagingSupport) {
		uint64_t *pml5e = nullptr;
		if(checkFlag(pageMap[(index >> 27) & 0x1ff], PAGE_P)) {
			pml5e = (uint64_t *)(pageMap[(index >> 27) & 0x1ff] & PT_ADDRMASK);
		} else {
			pml5e = (uint64_t *)PageAllocator::alloc4KPages(1);
			__builtin_memset(pml5e, 0, PAGE_4K);
			pageMap[(index >> 27) & 0x1ff] = (uintptr_t)pml5e | PAGE_P | PAGE_RW;
		}

		if(checkFlag(pml5e[(index >> 18) & 0x1ff], PAGE_P)) {
			pml4e = (uint64_t *)(pml5e[(index >> 18) & 0x1ff] & PT_ADDRMASK);
		} else {
			pml4e = (uint64_t *)PageAllocator::alloc4KPages(1);
			__builtin_memset(pml4e, 0, PAGE_4K);
			pml5e[(index >> 18) & 0x1ff] = (uintptr_t)pml4e | PAGE_P | PAGE_RW;
		}
	} else {
		if(checkFlag(pageMap[(index >> 18) & 0x1ff], PAGE_P)) {
			pml4e = (uint64_t *)(pageMap[(index >> 18) & 0x1ff] & PT_ADDRMASK);
		} else {
			pml4e = (uint64_t *)PageAllocator::alloc4KPages(1);
			__builtin_memset(pml4e, 0, PAGE_4K);
			pageMap[(index >> 18) & 0x1ff] = (uintptr_t)pml4e | PAGE_P | PAGE_RW;
		}
	}

	uint64_t *pdp = nullptr;

	if(checkFlag(pml4e[(index >> 9) & 0x1ff], PAGE_P)) {
		pdp = (uint64_t *)(pml4e[(index >> 9) & 0x1ff] & PT_ADDRMASK);
	} else {
		pdp = (uint64_t *)PageAllocator::alloc4KPages(1);
		uint64_t base = index & ~0x1ff;
		_iter(512) {
			pdp[i] = ((base + i) << PAGE_2MSHIFT) | PAGE_P | PAGE_RW | BIT(7);
		}
		pml4e[(index >> 9) & 0x1ff] = (uintptr_t)pdp | PAGE_P | PAGE_RW;
	}

	return &pdp[index & 0x1ff];	 //	在pdp中取得pd
}

void generatePageTable() {
	void *table = PageAllocator::alloc4KPages(1);
	__builtin_memset(table, 0, PAGE_4K);

	setPageTable(table);

	_iter(0x800) {
		getPageDirectory(i);
	}
}

//	smp bug: cr2 = pmlm | 0xfe0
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

	generatePageTable();

	loadPageTable();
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
bool mmap(uintptr_t paddr, uintptr_t vaddr, uint64_t pageCount, uint64_t flags) {
	//	检查地址是否规范且4kb对齐,和pageCount是否==0
	if(!isAddressCanonical(paddr) || !isAddressCanonical(vaddr) || (paddr & PAGE_4KMASK) || (vaddr & PAGE_4KMASK) || pageCount == 0) return false;
	vaddr &= getCanonicalAddressMask();

	//	检查是否超过限制
	uint32_t pdeIndex = vaddr >> PAGE_2MSHIFT;
	if((pdeIndex + __div_roundup(pageCount, 512)) >> (virtualAddressBits - 21)) return false;

	flags &= ~PT_ADDRMASK;

	while(pageCount) {
		if(pageCount >= 512 && ((paddr & PAGE_2MMASK) == 0 || (vaddr & PAGE_2MMASK) == 0)) {
			uint64_t count2m = pageCount / 512;
			map2MPages(paddr, vaddr, flags, count2m);
			count2m *= PAGE_2M;
			paddr += count2m;
			vaddr += count2m;
			pageCount &= 0x1ff;
		} else {
			map4KPage(paddr, vaddr, flags);
			paddr += PAGE_4K;
			vaddr += PAGE_4K;
			--pageCount;
		}
	}

	return true;
}

bool munmap(uintptr_t vaddr, uint64_t count) {
	return mmap(vaddr, vaddr, (vaddr >> physicalAddressBits) ? 0 : PAGE_P | PAGE_RW, count);
}

}	 // namespace zero::Arch::Paging