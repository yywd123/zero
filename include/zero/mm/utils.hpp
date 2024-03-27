#pragma once

#include <zero/mm/page_allocator.hpp>

namespace zero::Memory {

class DynamicBuffer {
private:
	uint8_t *buf;
	uint32_t bufSize;
	uint32_t offset;

public:
	DynamicBuffer(){};

	DynamicBuffer(uint16_t pageCount) {
		this->buf = (uint8_t *)PageAllocator::alloc4KPages(pageCount);
		this->bufSize = pageCount << 12;
		this->offset = 0;
	}

	~DynamicBuffer() {
		this->free();
	}

	void *alloc(size_t size) {
		if(!size) return nullptr;
		if(bufSize - offset < size) {
			this->resize((this->bufSize + (size - (bufSize - offset) + 0xfff)) >> 12);
		}

		offset += size;
		return (void *)(buf + offset - size);
	}

	/**
	 * @brief 用于将一段数据转移到此buffer内的一片空间(不会对原指针进行free)
	 * @param p 原指针
	 * @param size 原数据大小
	 * @return 此buffer内的一片空间
	 */
	template<typename T>
	T *transport(T *p, size_t size) {
		T *p1 = (T *)this->alloc(size);
		__builtin_memcpy(p1, p, size);
		return p1;
	}

	void free() {
		PageAllocator::freePages(this->buf, this->bufSize >> 12);
		this->buf = nullptr;
		this->bufSize = 0;
		this->offset = 0;
	}

	void resize(uint16_t newPageCount) {
		if(newPageCount <= this->bufSize >> 12) return;

		PageAllocator::pageLock.acquire();
		PageAllocator::freePages(this->buf, bufSize >> 12);
		void *newBuf = PageAllocator::alloc4KPages(newPageCount);
		__builtin_memcpy(newBuf, this->buf, this->offset);
		PageAllocator::pageLock.release();
		this->buf = (uint8_t *)newBuf;
		this->bufSize = newPageCount << 12;
	}

	void *data() {
		return this->buf;
	}

	uint32_t size() {
		return this->bufSize;
	}

	uint32_t usedSize() {
		return this->offset;
	}
};

template<typename T, uint32_t N>
class PageBuffer {
private:
	T *_ptr;

public:
	PageBuffer(){};

	void initialize() {
		if(!this->_ptr) {
			this->_ptr = (T *)PageAllocator::alloc4KPages(N);
		}
	}

	~PageBuffer() {
		this->free();
	}

	T *ptr() {
		return this->_ptr;
	}

	T *operator->() {
		return this->_ptr;
	}

	void free() {
		if(this->_ptr) {
			PageAllocator::freePages(this->_ptr, N);
			this->_ptr = nullptr;
		}
	}

	void clear() {
		__builtin_memset(this->_ptr, 0, (uint64_t)N << 12);
	}

	uint32_t pageCount() const {
		return N;
	}
};

}	 // namespace zero::Memory