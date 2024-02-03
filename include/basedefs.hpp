#pragma once

extern "C++" {

#include <initializer_list>

namespace zero {
}
using namespace zero;

/**
 * @brief 定义运算符以允许placement new
 */
#define __PLACEMENTNEW_DEFAULT            \
	void *operator new(size_t, void *ptr) { \
		return ptr;                           \
	}

/**
 * @brief 定义一个函数指针
 * @tparam R 返回值类型
 * @tparam ...P 参数类型
 */
template<typename R, typename... P>
using Fn = R (*)(P...);

template<typename T>
using Ptr = T *;
}

/**
 * @brief 在栈上new一个临时对象
 */
#define __snew(type, ...) (new(__builtin_alloca(sizeof(type))) type(__VA_ARGS__))

template<typename T>
inline size_t
__length(const T *array) {
	size_t size;
	for(size = 0; array[size] != (T)0; ++size)
		;
	return size;
}

class BitArray {
private:
	size_t size;
	uint8_t *data;

public:
	BitArray(void *buf, size_t arraySize, bool initialClear = true) :
		size(arraySize), data((uint8_t *)buf) {
		if(initialClear) clear();
	}

	bool get(uint32_t index) {
		if(index < size) {
			return (data[index / 8] & BIT(index % 8));
		}
		return false;
	}

	void set(uint32_t index, bool value) {
		if(index < size) {
			if(value)
				data[index / 8] |= BIT(index % 8);
			else
				data[index / 8] &= ~BIT(index % 8);
		}
	}

	size_t getSize() {
		return size;
	}

	void clear() {
		__builtin_memset(data, 0, __roundup(size, 8));
	}
};

template<typename T>
inline T relocatePointer(T p) {
	uintptr_t imageBase;
	getAddressFromSymbol(imageBase, "_imageBase");
	return (T)((uintptr_t)p + imageBase);
}