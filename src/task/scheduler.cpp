#include <zero/task/scheduler.hpp>

#include <zero/arch/paging.hpp>

#include <utils/lock.hpp>
#include <utils/list.hpp>

namespace zero::Task::Scheduler {

static SpinLock lock;
static StaticList<TaskBlock, 0x1000> taskList;
// static uint32_t taskIndex = 0;

// static TaskBlock *nextTask() {
// 	TaskBlock *t = nullptr;

// 	lock.acquire();
// 	while(true) {
// 		if(taskIndex == taskList.capacity()) taskIndex = 0;
// 		t = taskList.get(taskIndex++);
// 		if((t->flag & TASK_P)) break;
// 	}
// 	lock.release();

// 	return t;
// }

void createTask(void *taskArea, uint32_t taskArea2MPageCount, Fn<int, int, char **> entryPoint, int argc, char **argv, char **environ, uint8_t dpl, uint32_t flag) {
	if(!taskArea || !taskArea2MPageCount) {
		kloge("scheduler: trying to create a task without a vaild task memory area");
		return;
	}

	if(!entryPoint) {
		kloge("scheduler: trying to create a task without an task entrypoint");
		return;
	}

	if(dpl > 3) {
		kloge("scheduler: trying to create a task which is dpl greater than 3");
		return;
	}

	TaskBlock t = {0};
	t.flag = flag | TASK_P;
	t.registers.rip = (uintptr_t)entryPoint;
	t.registers.regs.rdi = (uint64_t)argc;
	t.registers.regs.rsi = (uint64_t)argv;
	t.registers.cs = (uint64_t)((dpl + 1) << 3) | dpl;

	t.pageTable = Memory::PageAllocator::alloc4KPages(1);
	Arch::Paging::setPageTable(t.pageTable);
	_iter(taskArea2MPageCount) Arch::Paging::getPageDirectory(((uintptr_t)taskArea >> PAGE_2MSHIFT) + i);

	t.environ = environ;

	t.registers.rsp = (uintptr_t)Memory::PageAllocator::alloc4KPages(4) + (4 >> PAGE_4KSHIFT);
	t.registers.regs.rbp = t.registers.rsp;

	t.registers.rflags = RFLAGS_IF | BIT(1);

	uint32_t i = 0;
	TaskBlock *t1 = nullptr;
	lock.acquire();
	do {
		if(i == taskList.capacity()) i = 0;

		if((t1 = taskList.get(i))->flag == 0) {
			taskList.set(i, t);
		} else {
			++i;
		}
	} while(!t1->flag);
	lock.release();
}

int main(int argc, char **argv) {
	loop printf("i am task 1\n");
}

int main2(int argc, char **argv) {
	loop printf("i am task 2\n");
}

void initialize() {
	taskList.initialize();
	taskList.clear();

	void *imageBase = nullptr;
	uintptr_t imageEnd = 0;
	getAddressFromSymbol(imageBase, "_imageBase");
	getAddressFromSymbol(imageEnd, "_imageEnd");
	createTask(imageBase, ALIGN_2MPAGE(imageEnd - (uintptr_t)imageBase), main, 0, nullptr, nullptr, 0, TASK_P);
	createTask(imageBase, ALIGN_2MPAGE(imageEnd - (uintptr_t)imageBase), main2, 0, nullptr, nullptr, 0, TASK_P);
}

Arch::Interrupt::InterruptFrame *schedule(Arch::Interrupt::InterruptFrame *frame) {
	TaskBlock *currentTask = taskList.get(1);
	klogi("currentTask=%p\n", currentTask);
	// Arch::Paging::setPageTable(currentTask->pageTable);
	// Arch::Paging::loadPageTable();;

	return &currentTask->registers;
}

}	 // namespace zero::Task::Scheduler