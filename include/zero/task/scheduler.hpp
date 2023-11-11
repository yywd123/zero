#pragma once

#include <zero/arch/interrupt.hpp>

namespace zero::Task::Scheduler {

void schedule(Arch::Interrupt::InterruptFrame *frame);

}