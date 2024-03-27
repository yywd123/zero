#include <zero/process/scheduler.hpp>

#include <zero/arch/paging.hpp>

#include <zero/mm/page_allocator.hpp>

#include <utils/lock.hpp>
#include <utils/vector.hpp>

namespace zero::Process::Scheduler {

static SpinLock lock;
static std::vector<ProcessBlock> processList;
static uint64_t __taskIndex = 0;
static uint64_t __lastProcessIndex = 0;

static uint64_t __pid = 0;

static ProcessBlock *currentProcess = nullptr;

static inline uint64_t nextPid() {
	return __pid++;
}

void createProcess(void *taskArea, uint32_t taskArea2MPageCount, Fn<int, int, char **> entryPoint, int argc, char **argv, char **environ, bool user, uint32_t flag) {
	if(!taskArea || !taskArea2MPageCount) {
		kloge("scheduler: trying to create a process without a vaild process memory area");
		return;
	}

	if(!entryPoint) {
		kloge("scheduler: trying to create a process without an process entrypoint");
		return;
	}

	ProcessBlock p = {0};
	p.flag = flag | PROC_P;
	p.pid = nextPid();
	p.registers.rip = (uintptr_t)entryPoint;
	p.registers.regs.rdi = (uint64_t)argc;
	p.registers.regs.rsi = (uint64_t)argv;
	p.registers.cs = user ? 0x13 : 0x8;

	p.pageTable = Memory::PageAllocator::alloc4KPages(1);
	Arch::Paging::setPageTable(p.pageTable);
	_iter(taskArea2MPageCount) Arch::Paging::getPageDirectory(((uintptr_t)taskArea >> PAGE_2MSHIFT) + i);

	p.environ = environ;

	p.registers.rsp = (uintptr_t)Memory::PageAllocator::alloc4KPages(4) + (4 >> PAGE_4KSHIFT);
	p.registers.regs.rbp = p.registers.rsp;

	p.registers.rflags = RFLAGS_IF | BIT(1);

	lock.acquire();
	for(auto &process : processList) {
		if(checkFlag(process.flag, PROC_P)) continue;

		process = p;
		goto ok;
	}
	processList.push_back(p);
ok:
	lock.release();
}

int loopFunction(int argc, char **argv) {
	loop;
}

int main(int argc, char **argv) {
	klogi("thread0: argc=%d, argv=%p", argc, argv);
	_iter(argc) {
		klogi("thread0: argv[%d]=%s", i, argv[i]);
	}
	loop;
}

// int main2(int argc, char **argv) {
// 	loop printf("2");
// }

const char *args[] = {"param1", "param2"};

void initialize() {
	processList = std::vector<ProcessBlock>();

	void *imageBase = nullptr;
	uintptr_t imageEnd = 0;
	getAddressFromSymbol(imageBase, "_imageBase");
	getAddressFromSymbol(imageEnd, "_imageEnd");
	createProcess(imageBase, ALIGN_2MPAGE(imageEnd - (uintptr_t)imageBase), loopFunction, 0, 0, nullptr, false, 0);
	createProcess(imageBase, ALIGN_2MPAGE(imageEnd - (uintptr_t)imageBase), main, 2, reinterpret_cast<char **>(&args), nullptr, false, 0);
	// createProcess(imageBase, ALIGN_2MPAGE(imageEnd - (uintptr_t)imageBase), main2, 0, nullptr, nullptr, false, 0);
}

Arch::Interrupt::InterruptFrame *schedule(Arch::Interrupt::InterruptFrame *frame) {
	// klogi("__lastProcessIndex=%d", __lastProcessIndex);
	if(likely(checkFlag(processList[__lastProcessIndex].flag, PROC_SCHEDULED))) {
		processList[__lastProcessIndex].registers = *frame;
	}

	currentProcess = nullptr;
	while(currentProcess == nullptr) {
		if(__taskIndex == processList.capacity()) {
			__taskIndex = 0;
			continue;
		}

		if(!checkFlag(processList[__taskIndex].flag, PROC_P)) goto next;

		currentProcess = &processList[__taskIndex];
		__lastProcessIndex = __taskIndex;

	next:
		++__taskIndex;
	}
	currentProcess->flag |= PROC_SCHEDULED;
	// klogi("currentProcess=%p\n", currentProcess);
	// Arch::Paging::setPageTable(currentProcess->pageTable);
	// Arch::Paging::loadPageTable();

	return &currentProcess->registers;
}

Arch::Interrupt::InterruptFrame *handleIrq(Arch::Interrupt::InterruptFrame *frame) {
	if(frame->irqIndex < 0x20 && checkFlag(currentProcess->flag, PROC_P)) {
		klogw("scheduler: hardware exception raised, killing current process(pid:%d)", currentProcess->pid);
		currentProcess->flag &= ~PROC_P;
	}

	klogi("scheduler: handled irq 0x%x", frame->irqIndex);

	return frame;
}

}	 // namespace zero::Process::Scheduler