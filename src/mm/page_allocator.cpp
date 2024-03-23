#include <zero/mm/page_allocator.hpp>
#include <zero/mm/utils.hpp>

#include <zero/arch/paging.hpp>

#include <utils/math_helper.hpp>

typedef struct {
	LightEfi::Memory::Type type;
	uint32_t pad;
	uintptr_t physicalStart;
	uint64_t freePageCount;
	uint64_t pageCount;	 //  4kb页
	uint64_t attribute;

	uint64_t allocationBase;
} __packed PageBlock;

namespace zero::Memory::PageAllocator {

static BitArray pageAllocationStatus{nullptr, 0};
static PageBlock *mmap = nullptr;
static uint16_t mmapEntryCount = 0;
static DynamicBuffer __buffer;
SpinLock pageLock;

uint64_t mergeMemoryMap(PageBlock *map, uint64_t entryCount) {
	uintptr_t imageBase = 0;
	getAddressFromSymbol(imageBase, "_imageBase");

	uint64_t lastIndex = 0;
	uint64_t mergedEntryCount = 0;
	_iter(entryCount) {
		switch(map[i].type) {
			case LightEfi::Memory::Type::BootServicesCode:
			case LightEfi::Memory::Type::BootServicesData:
			case LightEfi::Memory::Type::LoaderCode:
			case LightEfi::Memory::Type::LoaderData:
				if(map[i].physicalStart == imageBase) break;
				map[i].type = LightEfi::Memory::Type::ConventionalMemory;
			case LightEfi::Memory::Type::ConventionalMemory:
				map[i].freePageCount = map[i].pageCount;
				break;
			default:;
		}

		if(i == lastIndex) {
			++mergedEntryCount;
			continue;
		}

		if(map[i].type == map[lastIndex].type) {
			map[lastIndex].pageCount += map[i].pageCount;
			map[lastIndex].freePageCount += map[i].freePageCount;
		} else {
			map[++lastIndex] = map[i];
			++mergedEntryCount;
		}
	}

	return mergedEntryCount;
}

uint64_t getMemoryMap(PageBlock **buffer, uint64_t *mapKey, LightEfi::SystemTable *systemTable) {
	uint64_t bufferSize = sizeof(PageBlock);
	uint64_t descriptorSize;
	uint32_t descriptorVersion;
	LightEfi::Status status = EFI_SUCCESS;

	do {
		if(*buffer) {
			systemTable->bootServices->freePool(*buffer);
		}

		if(status == EFI_INVALID_PARAMETER) {
			klogf("page_allocator: can't allocate enough memory for memory map(out of memory?)");
			loop ASM("hlt");
		}

		systemTable->bootServices->allocatePool(LightEfi::Memory::Type::LoaderData, bufferSize, (void **)buffer);

		status = systemTable->bootServices->getMemoryMap(
				&bufferSize,
				(LightEfi::Memory::MemoryDescriptor *)*buffer,
				mapKey,
				&descriptorSize,
				&descriptorVersion);
	} while(status != EFI_SUCCESS);

	return mergeMemoryMap(*buffer, bufferSize / descriptorSize);
}

bool isPageRegionAllocated(uint32_t base, uint32_t count) {
	_iter(count) {
		if(pageAllocationStatus.get(base + i)) return true;
	}

	return false;
}

void setPageRegionAllocationStatus(uint32_t base, uint32_t count, bool allocated) {
	// klogd("page_allocator: setting page region allocation status: base 0x%x, count %d, allocated %d", base, count, allocated);
	_iter(count) {
		pageAllocationStatus.set(base + i, allocated);
	}
}

uint64_t initialize(LightEfi::SystemTable *systemTable) {
	uint64_t mapKey = 0;
	mmapEntryCount = getMemoryMap(&mmap, &mapKey, systemTable);

	uint64_t freePageCount = 0;
	_iter(mmapEntryCount) {
		if(mmap[i].type == LightEfi::Memory::Type::ConventionalMemory) freePageCount += mmap[i].pageCount;
	}

	void *buffer = nullptr;
	systemTable->bootServices->allocatePool(LightEfi::Memory::Type::LoaderData, __div_roundup(freePageCount, 8), &buffer);
	pageAllocationStatus = BitArray(buffer, freePageCount);

	mmapEntryCount = getMemoryMap(&mmap, &mapKey, systemTable);
	uint64_t allocationBase = 0;
	_iter(mmapEntryCount) {
		if(mmap[i].pageCount && mmap[i].type == LightEfi::Memory::Type::ConventionalMemory) {
			mmap[i].allocationBase = allocationBase;
			allocationBase += mmap[i].pageCount;
		}
		klogd("page_allocator: memory area %d: start %p, size %d pages, type %d, allocationBase 0x%x", i, mmap[i].physicalStart, mmap[i].pageCount, mmap[i].type, mmap[i].allocationBase);
	}

	setPageRegionAllocationStatus(0, 0x100, true);	//	1mb一下一堆保留内存 还是不让他allocate了

	__buffer = DynamicBuffer(__div_roundup((mmapEntryCount * sizeof(PageBlock) + __div_roundup(freePageCount, 8)), PAGE_4K));
	pageAllocationStatus = BitArray(__buffer.transport(buffer, __div_roundup(freePageCount, 8)), freePageCount, false);
	mmap = __buffer.transport(mmap, mmapEntryCount * sizeof(PageBlock));

	return mapKey;
}

void *alloc4KPages(uint32_t count) {
	if(count == 0) return nullptr;

	pageLock.acquire();

	_iter(mmapEntryCount) {
		if(mmap[i].type != LightEfi::Memory::Type::ConventionalMemory) continue;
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
					pageLock.release();
					return (void *)(base << PAGE_4KSHIFT);
				}
			} else {
				avaliableCount = 0;
			}
		}
	}

	//	TODO oom处理
	klogf("page_allocator(4k): out of memory!");
	return nullptr;
}

void *alloc2MPages(uint32_t count) {
	if(count == 0) return nullptr;

	pageLock.acquire();

	_iter(mmapEntryCount) {
		if(mmap[i].type != LightEfi::Memory::Type::ConventionalMemory) continue;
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
					pageLock.release();
					return (void *)(base << PAGE_4KSHIFT);
				}
			} else {
				avaliableCount = 0;
			}
		}
	}

	//	TODO oom处理
	klogf("page_allocator(2m): out of memory!");
	return nullptr;
}

void freePages(void *p, uint32_t count) {
	if((uintptr_t)p <= 0x100000 || !count) return;

	pageLock.acquire();

	uint64_t base = (uintptr_t)p >> PAGE_4KSHIFT;

	_iter(mmapEntryCount) {
		if(mmap[i].type != LightEfi::Memory::Type::ConventionalMemory) continue;

		if(mmap[i].allocationBase <= base) {
			setPageRegionAllocationStatus(base, MathHelper::min<uint64_t>(mmap[i].pageCount - (base - mmap[i].allocationBase), count), false);
			mmap[i].freePageCount += count;
			break;
		}
	}
	pageLock.release();
}

}	 // namespace zero::Memory::PageAllocator