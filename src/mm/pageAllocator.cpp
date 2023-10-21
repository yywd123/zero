#include <zero/mm/pageAllocator.hpp>
#include <zero/arch/paging.hpp>

#include <utils/mathHelper.hpp>
#include <utils/logger.hpp>

using namespace LightEfi;
using namespace zero::Arch;

typedef struct {
	LightEfi::Memory::MemoryType type;
	uint32_t pad;
	uintptr_t physicalStart;
	uintptr_t virtualStart;
	uint32_t pageCount;	 //  4kb页
	uint32_t freePageCount;
	uint64_t attribute;

	uint32_t allocationBase;
	uint32_t reserved;
} __packed PageBlock;

namespace zero::Memory::PageAllocator {

static BitArray pageAllocationStatus{nullptr, 0};
static PageBlock *mmap = nullptr;
static uint16_t mmapEntryCount = 0;

bool allocateMemoryMapPool(void **pool, size_t size, Status status, SystemTable *systemTable) {
	if(status == EFI_SUCCESS) return false;

	if(status == EFI_BUFFER_TOO_SMALL) {
		if(*pool) systemTable->bootServices->freePool(*pool);
	}

	systemTable->bootServices->allocatePool(LightEfi::Memory::MemoryType::LoaderData, size, (void **)pool);
	return true;
}

uint64_t getMemoryMap(PageBlock **buffer, uint64_t *mapKey, SystemTable *systemTable) {
	uint64_t bufferSize = sizeof(PageBlock);
	uint64_t orignalEntryCount;
	uint64_t descriptorSize;
	uint32_t descriptorVersion;

	while(allocateMemoryMapPool((void **)buffer, bufferSize, systemTable->bootServices->getMemoryMap(&bufferSize, (LightEfi::Memory::MemoryDescriptor *)*buffer, mapKey, &descriptorSize, &descriptorVersion), systemTable))
		;

	orignalEntryCount = bufferSize / descriptorSize;

	uint16_t lastIndex = 0, mergedEntryCount = 0;
	for(uint16_t i = 0; i < orignalEntryCount; ++i) {
		if((*buffer)[i].type == LightEfi::Memory::MemoryType::BootServicesCode || (*buffer)[i].type == LightEfi::Memory::MemoryType::BootServicesData)
			(*buffer)[i].type = LightEfi::Memory::MemoryType::ConventionalMemory;
		(*buffer)[i].freePageCount = (*buffer)[i].pageCount;
		if(i != lastIndex) {
			if((*buffer)[i].type == (*buffer)[lastIndex].type) {
				(*buffer)[lastIndex].pageCount += (*buffer)[i].pageCount;
				(*buffer)[lastIndex].freePageCount += (*buffer)[i].freePageCount;
				continue;
			} else {
				__builtin_memcpy(&(*buffer)[++lastIndex], &(*buffer)[i], sizeof(PageBlock));
				++mergedEntryCount;
				continue;
			}
		}
		lastIndex = i;
		++mergedEntryCount;
	}

	return mergedEntryCount;
}

bool isPageRegionAllocated(uint32_t base, uint32_t count) {
	_iter(count) {
		if(pageAllocationStatus.get(base + i)) return true;
	}

	return false;
}

void setPageRegionAllocationStatus(uint32_t base, uint32_t count, bool allocated) {
	Logger::log(LogLevel::DEBUG, "page_allocator: setting page region allocation status: base @, count @, allocated @", base, count, allocated);
	_iter(count) {
		pageAllocationStatus.set(base + i, allocated);
	}
}

uint64_t initialize(SystemTable *systemTable) {
	uint64_t mapKey = 0;
	mmapEntryCount = getMemoryMap(&mmap, &mapKey, systemTable);

	uint64_t freePageCount = 0;
	_iter(mmapEntryCount) {
		if(mmap[i].type == LightEfi::Memory::MemoryType::ConventionalMemory) freePageCount += mmap[i].pageCount;
	}
	mmap = nullptr;

	void *buffer = nullptr;
	systemTable->bootServices->allocatePool(LightEfi::Memory::MemoryType::LoaderData, __divceil(freePageCount, 8), &buffer);
	pageAllocationStatus = BitArray(buffer, freePageCount);

	mmapEntryCount = getMemoryMap(&mmap, &mapKey, systemTable);
	uint64_t allocationBase = 0;
	_iter(mmapEntryCount) {
		if(mmap[i].pageCount && mmap[i].type == LightEfi::Memory::MemoryType::ConventionalMemory) {
			mmap[i].allocationBase = allocationBase;
			allocationBase += mmap[i].pageCount;
		}
		Logger::log(LogLevel::DEBUG, "page_allocator: memory area @: start 0x@, size @ pages, type @, allocationBase @", i, mmap[i].physicalStart, (int64_t)mmap[i].pageCount, (int)mmap[i].type, (int64_t)mmap[i].allocationBase);
	}

	setPageRegionAllocationStatus(0, 0x100, true);	//	1mb一下一堆保留内存 还是不让他allocate了

	return mapKey;
}

void *
alloc4KPages(uint32_t count) {
	if(count == 0) return nullptr;

	_iter(mmapEntryCount) {
		if(mmap[i].type != LightEfi::Memory::MemoryType::ConventionalMemory) continue;
		if(mmap[i].freePageCount < count) continue;

		uint32_t avaliableCount = 0;
		__iter(j, mmap[i].pageCount) {
			uint64_t base = mmap[i].allocationBase + j;
			if(!pageAllocationStatus.get(base)) {
				++avaliableCount;

				if(avaliableCount == count) {
					base -= count - 1;
					setPageRegionAllocationStatus(base, count, true);
					mmap[i].freePageCount -= count;
					return (void *)(base << Paging::PAGE_4KSHIFT);
				}
			} else {
				avaliableCount = 0;
			}
		}
	}

	//	TODO oom处理
	return nullptr;
}

void *
alloc2MPages(uint32_t count) {
	if(count == 0) return nullptr;

	_iter(mmapEntryCount) {
		if(mmap[i].type != LightEfi::Memory::MemoryType::ConventionalMemory) continue;
		if(mmap[i].freePageCount < count * 512) continue;

		uint32_t avaliableCount = 0;
		uint32_t align = mmap[i].allocationBase % 512;
		if(align) align = 512 - align;
		__iter(j, mmap[i].pageCount / 8) {
			uint64_t base = mmap[i].allocationBase + align + j * 512;
			if(!isPageRegionAllocated(base, 512)) {
				++avaliableCount;

				if(avaliableCount == count) {
					base -= (count - 1) * 512;
					setPageRegionAllocationStatus(base, count * 512, true);
					mmap[i].freePageCount -= count * 512;
					return (void *)(base << Paging::PAGE_4KSHIFT);
				}
			} else {
				avaliableCount = 0;
			}
		}
	}

	//	TODO oom处理
	return nullptr;
}

void freePages(void *p, uint32_t count) {
	if((uintptr_t)p <= 0x100000 || !count) return;

	uint64_t base = (uintptr_t)p >> Paging::PAGE_4KSHIFT;

	_iter(mmapEntryCount) {
		if(mmap[i].type != LightEfi::Memory::MemoryType::ConventionalMemory) continue;

		if(mmap[i].allocationBase <= base) {
			setPageRegionAllocationStatus(base, MathHelper::min<uint64_t>(mmap[i].allocationBase + mmap[i].pageCount, base + count) - mmap[i].allocationBase, false);
			mmap[i].freePageCount += count;
			return;
		}
	}
}

}	 // namespace zero::Memory::PageAllocator