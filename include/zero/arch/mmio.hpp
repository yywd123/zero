#pragma once

#include <zero/arch/paging.hpp>

namespace zero::Arch {

#define MMIO_REMAP(paddr, vaddr, pageCount, cacheDisabled) (Arch::Paging::mmap((uintptr_t)(paddr), (uintptr_t)(vaddr), (pageCount), PAGE_P | PAGE_RW | ((cacheDisabled) ? PAGE_CD : PAGE_WT)))

template<typename T>
class MMIOLayout {
private:
	uintptr_t paddr;
	uintptr_t vaddr;

public:
	MMIOLayout(){};

	MMIOLayout(uintptr_t mmio) {
		if(mmio == 0) {
			klogf("MMIOLayout: trying to create a null MMIOLayout, caller ip=%p", __RET_IP);
			loop ASM("hlt");
		}

		this->paddr = mmio;
		this->vaddr = this->paddr;
	}

	bool mapTo(uintptr_t _vaddr, uint32_t pageCount, bool cacheDisabled = true) {
		bool ok = Paging::mmap(this->paddr, _vaddr, pageCount, PAGE_P | PAGE_RW | (cacheDisabled ? PAGE_CD : PAGE_WT));
		if(ok) this->vaddr = _vaddr;
		return ok;
	}

	uintptr_t getPhysicalAddress() {
		return this->paddr;
	}

	uintptr_t getVirtualAddress() {
		return this->vaddr;
	}

	volatile T *operator->() {
		return (volatile T *)this->vaddr;
	}
};

class MMIORegion {
private:
	uintptr_t paddr;
	uintptr_t vaddr;

public:
	MMIORegion(){};

	MMIORegion(uintptr_t mmio) {
		if(mmio == 0) {
			klogf("MMIORegion: trying to create a null MMIORegion, caller ip=%p", __RET_IP);
			loop ASM("hlt");
		}

		this->paddr = mmio;
		this->vaddr = this->paddr;
	}

	template<typename T>
	T in(uint32_t byteOffset) {
		return *(volatile T *)(vaddr + byteOffset);
	}

	template<typename T>
	void out(uint32_t byteOffset, T value) {
		*(volatile T *)(vaddr + byteOffset) = value;
	}

	bool mapTo(uintptr_t _vaddr, uint32_t pageCount, bool cacheDisabled = true) {
		bool ok = Paging::mmap(this->paddr, _vaddr, pageCount, PAGE_P | PAGE_RW | (cacheDisabled ? PAGE_CD : PAGE_WT));
		if(ok) this->vaddr = _vaddr;
		return ok;
	}

	uintptr_t getPhysicalAddress() {
		return this->paddr;
	}

	uintptr_t getVirtualAddress() {
		return this->vaddr;
	}
};

}	 // namespace zero::Arch