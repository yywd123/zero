#include "syscall_transport.h"

#include <kernel/intr.h>
#include <kernel/syscall.h>
#include <kernel/user_copy.h>

#define QEMU_SYSCALL_ABI_PROBE 0x7ffffffeU
#define QEMU_SYSCALL_ABI_PROBE_RESULT 0x5a17c0deU
#define QEMU_COPY_TO_USER_PROBE 0x7ffffffdU
#define QEMU_COPY_TO_USER_PROBE_VALUE 0xa5U


bool integration_test_syscall_transport_dispatch(
		struct intr_regs_frame *frame) {

	if(frame->regs.rax == QEMU_COPY_TO_USER_PROBE) {
		const uint8_t value = QEMU_COPY_TO_USER_PROBE_VALUE;
		frame->regs.rax = copy_to_user((void *)frame->regs.rdi, &value,
			sizeof(value));
		return true;
	}
	if(frame->regs.rax != QEMU_SYSCALL_ABI_PROBE) return false;
	frame->regs.rax = frame->regs.rdi == 0x1111111111111111ULL
		&& frame->regs.rsi == 0x2222222222222222ULL
		&& frame->regs.rdx == 0x3333333333333333ULL
		&& frame->regs.r10 == 0x4444444444444444ULL
		&& frame->regs.r8 == 0x5555555555555555ULL
		&& frame->regs.r9 == 0x6666666666666666ULL
		? QEMU_SYSCALL_ABI_PROBE_RESULT : (uint64_t)-EINVAL;
	return true;
}
