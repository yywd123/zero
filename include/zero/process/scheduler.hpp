#pragma once

#include <zero/arch/interrupt.hpp>

#define PROC_P BIT(0)
#define PROC_SCHEDULED BIT(1)
#define PROC_SLEEP BIT(2)
#define PROC_KILLABLE BIT(63)

namespace zero::Process::Scheduler {

typedef struct {
	uint64_t flag;
	uint64_t pid;
	Arch::Interrupt::InterruptFrame registers;
	void *pageTable;
	char **environ;
} ProcessBlock;

void initialize();

Arch::Interrupt::InterruptFrame *schedule(Arch::Interrupt::InterruptFrame *frame);
Arch::Interrupt::InterruptFrame *handleIrq(Arch::Interrupt::InterruptFrame *frame);

}	 // namespace zero::Process::Scheduler