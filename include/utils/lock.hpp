#pragma once

#include <atomic>

namespace zero {
class SpinLock : public std::atomic_flag {
public:
	SpinLock(){};

	SpinLock(bool locked) {
		_M_i = locked;
	}

	void acquire() {
		while(std::atomic_flag_test_and_set_explicit(this, std::memory_order_acquire)) ASM("pause");
	}

	void release() {
		std::atomic_flag_clear_explicit(this, std::memory_order_release);
	}
};
}	 // namespace zero