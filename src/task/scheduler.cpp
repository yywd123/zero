#include <zero/task/scheduler.hpp>

#include <utils/lock.hpp>

namespace zero::Task::Scheduler {

static SpinLock lock;

void schedule(Arch::Interrupt::InterruptFrame *frame) {
	lock.acquire();
	uint8_t id = 0;
	ASM("cpuid\n\t"
			"shrl $24, %%ebx"
			: "=b"(id)
			: "a"(1));
	printf("core %d: Ciallo~(< ^w<)~*\n", id);
	lock.release();
}

}	 // namespace zero::Task::Scheduler