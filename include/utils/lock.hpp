#pragma once

#include <drivers/acpi/hpet.hpp>

#include <atomic>

namespace zero {
class AbstractLock {
public:
	virtual void acquire() = 0;
	virtual void release() = 0;
};

class SpinLock : public AbstractLock, std::atomic_flag {
public:
	SpinLock(){};

	SpinLock(bool locked) {
		_M_i = locked;
	}

	void acquire() {
		while(std::atomic_flag_test_and_set_explicit(this, std::memory_order_acquire)) ASM("pause");
	}

	bool acquire(uint64_t timeout, TimeUnit::Unit unit) {
		uint64_t timeoutTarget = Drivers::Acpi::Hpet::nanoTime() + TimeUnit::convert(unit, timeout, TimeUnit::NANOSECONDS);
		uint64_t currentTime = 0;
		while((currentTime = Drivers::Acpi::Hpet::nanoTime()) < timeoutTarget) {
			if(!std::atomic_flag_test_and_set_explicit(this, std::memory_order_acquire)) return true;
		}
		return locked();
	}

	void release() {
		std::atomic_flag_clear_explicit(this, std::memory_order_release);
	}

	bool locked() {
		return this->_M_i;
	}
};
}	 // namespace zero