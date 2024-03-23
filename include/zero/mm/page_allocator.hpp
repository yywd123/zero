#pragma once

#include <light-efi/efi.hpp>

#include <utils/lock.hpp>

#define ALIGN_4KPAGE(size) (__div_roundup(size, 0x1000))
#define ALIGN_2MPAGE(size) (__div_roundup(size, 0x200000))

namespace zero::Memory::PageAllocator {

extern SpinLock pageLock;

uint64_t initialize(LightEfi::SystemTable *systemTable);

bool isPageRegionAllocated(uint32_t base, uint32_t count);
void setPageRegionAllocationStatus(uint32_t base, uint32_t count, bool allocated);

void *alloc4KPages(uint32_t count);
void *alloc2MPages(uint32_t count);

/**
 * @brief 将指定内存页释放
 * @param p 内存页指针(自动4k对齐)
 * @param count 内存页数量(4kb)
 */
void freePages(void *p, uint32_t count);

}	 // namespace zero::Memory::PageAllocator