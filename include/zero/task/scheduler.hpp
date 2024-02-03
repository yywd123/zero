#pragma once

#include <zero/arch/interrupt.hpp>

#define TASK_P BIT(0)
#define TASK_SLEEP BIT(1)
#define TASK_KILLABLE BIT(31)

namespace zero::Task::Scheduler {

typedef struct {
	uint32_t flag;
	Arch::Interrupt::InterruptFrame registers;
	void *pageTable;
	char **environ;
} TaskBlock;

void initialize();

Arch::Interrupt::InterruptFrame *schedule(Arch::Interrupt::InterruptFrame *frame);

}	 // namespace zero::Task::Scheduler