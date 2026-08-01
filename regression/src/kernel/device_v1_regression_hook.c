#include <kernel/regression_hook.h>

#include <kernel/cpu.h>
#include <kernel/intr.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/synthetic_device.h>

bool regression_syscall_dispatch(struct intr_regs_frame *frame) {
	process_t *process = per_cpu->current_thread
		? per_cpu->current_thread->process : NULL;
	if(!process) return false;

	switch(frame->regs.rax) {
		case SYSCALL_SYNTHETIC_DEVICE_SNAPSHOT:
			frame->regs.rax = device_authority_snapshot_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_PROPOSE:
			frame->regs.rax = device_authority_propose_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_ACCEPT:
			frame->regs.rax = device_authority_accept_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_RESOURCE_DERIVE:
			frame->regs.rax = device_resource_derive_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_READ:
			frame->regs.rax = synthetic_device_read_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_WRITE:
			frame->regs.rax = synthetic_device_write_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_WAIT:
			frame->regs.rax = synthetic_device_wait_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_ACK:
			frame->regs.rax = synthetic_device_ack_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_SYNTHETIC_DEVICE_REVOKE:
			frame->regs.rax = device_authority_revoke_syscall(process,
				frame->regs.rdi);
			break;
		case SYSCALL_DEVICE_PIO_READ:
			frame->regs.rax = device_pio_read_syscall(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx);
			break;
		case SYSCALL_DEVICE_PIO_WRITE:
			frame->regs.rax = device_pio_write_syscall(process, frame->regs.rdi,
				frame->regs.rsi, frame->regs.rdx, frame->regs.r10);
			break;
		case SYSCALL_DEVICE_MMIO_MAP:
			frame->regs.rax = device_mmio_map_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_DEVICE_MMIO_UNMAP:
			frame->regs.rax = device_mmio_unmap_syscall(process, frame->regs.rdi);
			break;
		case SYSCALL_DEVICE_IRQ_ARM:
			frame->regs.rax = device_irq_arm_syscall(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case SYSCALL_DEVICE_IRQ_WAIT:
			frame->regs.rax = device_irq_wait_syscall(process, frame->regs.rdi,
				frame->regs.rsi);
			break;
		case SYSCALL_DEVICE_IRQ_ACK_AND_UNMASK:
			frame->regs.rax = device_irq_ack_and_unmask_syscall(process,
				frame->regs.rdi, frame->regs.rsi);
			break;
		case SYSCALL_DEVICE_IRQ_MASK:
			frame->regs.rax = device_irq_mask_syscall(process, frame->regs.rdi);
			break;
		default:
			return false;
	}
	return true;
}

void regression_init(void) {
	device_authority_init();
}

void regression_reap(size_t budget) {
	device_authority_reap(budget);
}

bool spawn_regression_object_type_supported(uint16_t type) {
	return type == SPAWN_OBJECT_SYNTHETIC_DEVICE_MANAGER
		|| type == SPAWN_OBJECT_SYNTHETIC_DEVICE_CLAIM
		|| type == SPAWN_OBJECT_SYNTHETIC_DEVICE_RESOURCE
		|| type == SPAWN_OBJECT_DEVICE_IRQ_RESOURCE;
}
