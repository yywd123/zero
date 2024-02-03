#pragma once

#include <zero/mm/page_allocator.hpp>

namespace zero {

template<typename T, uint32_t N>
class StaticList {
private:
	T *array;

public:
	void initialize() {
		if(!array) {
			array = (T *)Memory::PageAllocator::alloc4KPages(ALIGN_4KPAGE(sizeof(T) * N));
		}
	}

	T *get(uint32_t i) {
		if(i >= N) return nullptr;
		return &array[i];
	}

	void set(uint32_t i, T obj) {
		if(i >= N) return;
		array[i] = obj;
	}

	void clear() {
		__builtin_memset(array, 0, sizeof(T) * N);
	}

	uint32_t capacity() const {
		return N;
	}
};

}	 // namespace zero