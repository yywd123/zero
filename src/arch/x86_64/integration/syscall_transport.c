#include "syscall_transport.h"

#include <kernel/intr.h>
#include <kernel/log.h>
#include <kernel/syscall.h>
#include <kernel/user_copy.h>

#define QEMU_SYSCALL_ABI_PROBE 0x7ffffffeU
#define QEMU_SYSCALL_ABI_PROBE_RESULT 0x5a17c0deU
#define QEMU_COPY_TO_USER_PROBE 0x7ffffffdU
#define QEMU_COPY_TO_USER_PROBE_VALUE 0xa5U
#define INTEGRATION_DEBUG_WRITE_MAX 4096

static int64_t integration_test_debug_write(uintptr_t user_buffer,
		size_t size) {
	if(size > INTEGRATION_DEBUG_WRITE_MAX) return -E2BIG;
	if(size == 0) return 0;

	char buffer[128];
	size_t copied = 0;
	while(copied < size) {
		size_t chunk = size - copied;
		if(chunk > sizeof(buffer) - 1) chunk = sizeof(buffer) - 1;
		int ret = copy_from_user(buffer, (const void *)(user_buffer + copied),
			chunk);
		if(ret != 0) return ret;
		buffer[chunk] = '\0';
		printk("%s", buffer);
		copied += chunk;
	}
	return (int64_t)size;
}

bool integration_test_syscall_transport_dispatch(
		struct intr_regs_frame *frame,
		integration_test_yield_override_t yield_override) {
	if(frame->regs.rax == SYSCALL_DEBUG_WRITE) {
		frame->regs.rax = integration_test_debug_write(
			frame->regs.rdi, frame->regs.rsi);
		return true;
	}
	if(frame->regs.rax == SYSCALL_THREAD_YIELD) {
		int64_t result;
		if(!yield_override || !yield_override(&result)) return false;
		frame->regs.rax = result;
		return true;
	}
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
