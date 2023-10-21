#pragma once

#include <type_traits>

namespace zero::MathHelper {

template<typename T>
static inline T min(T a, T b)
	requires std::is_integral<T>::value
{
	return a <= b ? a : b;
}

template<typename T>
static inline T max(T a, T b)
	requires std::is_integral<T>::value
{
	return a >= b ? a : b;
}

}	 // namespace zero::MathHelper