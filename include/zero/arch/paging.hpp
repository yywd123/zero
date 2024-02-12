#pragma once

#pragma once

namespace zero::Arch::Paging {

#define PAGE_4K (0x1000)
#define PAGE_4KSHIFT (12)
#define PAGE_4KMASK (0xfff)
#define PAGE_2M (0x200000)
#define PAGE_2MSHIFT (21)
#define PAGE_2MMASK (0x1fffff)

#define PAGE_P BIT(0)
#define PAGE_RW BIT(1)
#define PAGE_US BIT(2)
#define PAGE_WT BIT(3)
#define PAGE_CD BIT(4)
#define PAGE_AC BIT(5)
#define PAGE_DIRTY BIT(6)		//  仅在PD/PTE中有效
#define PAGE_PAT BIT(7)			//  仅在PD/PTE中有效
#define PAGE_GLOBAL BIT(8)	//  仅在PD/PTE中有效
#define PAGE_NX BIT(63)

#define PT_ADDRMASK (0x0000fffffffff000)

void *getPageTable();

void setPageTable(void *table);

void loadPageTable();

uint64_t getCanonicalAddressMask();

uint64_t *getPageDirectory(uint64_t index);

void initialize();

inline void refreshPageTable() {
	ASM("movq %cr3, %rax\n\t"
			"movq %rax, %cr3");
}

/**
 * @brief 将物理地址映射到虚拟地址
 * @param paddr	物理地址(强制4k对齐,否则失败)
 * @param vaddr 虚拟地址(强制4k对齐,否则失败)
 * @param pageCount 映射的页数(4kb页)
 * @param flags	映射页面的标志
 * @return 映射是否成功
 */
bool mmap(uintptr_t paddr, uintptr_t vaddr, uint64_t pageCount, uint64_t flags);

bool munmap(uintptr_t vaddr, uint64_t count);

inline bool isAddressCanonical(uintptr_t address) {
	uint64_t mask = ~getCanonicalAddressMask();
	uintptr_t upper = (address & mask);
	return upper == 0 || upper == mask;
}

}	 // namespace zero::Arch::Paging