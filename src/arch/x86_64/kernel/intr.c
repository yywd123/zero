/*
 * x86_64 中断处理实现
 *
 * 职责: IDT 初始化、中断向量注册（intr_register_handler / irq_register）、
 *       异常分类处理（CPL3 fault 终止 process,CPL0 fault panic）、
 *       copy_from_user 的 #PF 异常恢复
 *
 * 汇编入口位于 intr.S每个中断向量先经过汇编保存/恢复寄存器,
 * 然后调用本文件的 intr_handler() 进行 C 层分发
 *
 * 详见 doc/learning/interrupt-and-syscall.md
 */
#include <kernel/cpu.h>
#include <kernel/fatal_capture.h>
#include <kernel/terminal_dump.h>
#include <kernel/io.h>
#include <kernel/integration_test.h>
#include <kernel/log.h>
#include <kernel/intr.h>
#include <kernel/sched.h>
#include <kernel/apic.h>
#include <kernel/paging.h>
#include <kernel/process.h>
#include <kernel/syscall.h>

#include <mm/buddy.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>

#include <kernel/panic.h>

#include <drv/emergency_serial.h>
#include <utils/memutils.h>

#define INTR_HANDLER_MAX 256

extern char copy_from_user_fault_begin;
extern char copy_from_user_fault_end;
extern char copy_from_user_fault_recovery;
extern char copy_to_user_fault_begin;
extern char copy_to_user_fault_end;
extern char copy_to_user_fault_recovery;

typedef struct __packed {
	uint16_t offset0;
	uint16_t selector;
	uint8_t ist;
	uint8_t attributes;
	uint16_t offset1;
	uint32_t offset2;
	uint32_t reserved;
} intr_gate_entry_t;

typedef struct {
	intr_handler_t handler;
	void *data;
	struct irq_controller *controller;
	uintptr_t ctrl_data;
	uint32_t active;
	uint64_t eoi_generation;
	bool unregistering;
	bool quarantined;
} intr_entry_t;

static intr_gate_entry_t *idt = NULL;
static intr_entry_t intr_entries[INTR_HANDLER_MAX] = {0};
static irq_spinlock_t intr_registration_lock = {0};
static size_t fatal_append_text(char *buffer, size_t offset, size_t capacity,
		const char *text) {
	while(*text && offset < capacity) buffer[offset++] = *text++;
	return offset;
}

static size_t fatal_append_hex(char *buffer, size_t offset, size_t capacity,
		uint64_t value) {
	static const char digits[] = "0123456789abcdef";
	for(int shift = 60; shift >= 0 && offset < capacity; shift -= 4)
		buffer[offset++] = digits[(value >> shift) & 0xf];
	return offset;
}

[[noreturn]] static void fatal_halt(void) {
	while(1) asm volatile("hlt");
}

static apic_fatal_stop_result_t fatal_begin(void) {
	asm volatile("cli");
	apic_fatal_stop_result_t stop = apic_fatal_stop_others();
	if(!stop.owner) fatal_halt();
	emergency_serial_terminal_seize();
	return stop;
}

void arch_fatal_ist_entry(uint64_t vector, uint64_t error_code,
		const uint64_t *hardware_frame, const struct regs_block *regs) {
	asm volatile("cli");
	x86_crash_capture_ist(vector, error_code, regs, hardware_frame);
	if(vector == INTERRUPT_VECTOR_NMI && apic_fatal_stop_owner_is_self()) {
		INTEGRATION_HOOK_FATAL_OWNER_NMI_HANDLED();
		return;
	}
	if(vector == INTERRUPT_VECTOR_NMI && apic_fatal_stop_acknowledge())
		fatal_halt();
	if(vector == INTERRUPT_VECTOR_NMI && cpu_diagnostic_self() != NULL) {
		apic_fatal_stop_result_t stop = fatal_begin();
		char record[256];
		size_t length = 0;
		uint64_t rip = hardware_frame ? hardware_frame[0] : 0;
		uint64_t cs = hardware_frame ? hardware_frame[1] : 0;
		uint64_t rflags = hardware_frame ? hardware_frame[2] : 0;
		uint64_t rsp = hardware_frame ? hardware_frame[3] : 0;
		length = fatal_append_text(record, length, sizeof(record),
			"entry=architectural-nmi origin=unknown source=ist vector=");
		length = fatal_append_hex(record, length, sizeof(record), vector);
		length = fatal_append_text(record, length, sizeof(record), " rip=");
		length = fatal_append_hex(record, length, sizeof(record), rip);
		length = fatal_append_text(record, length, sizeof(record), " cs=");
		length = fatal_append_hex(record, length, sizeof(record), cs);
		length = fatal_append_text(record, length, sizeof(record), " rflags=");
		length = fatal_append_hex(record, length, sizeof(record), rflags);
		length = fatal_append_text(record, length, sizeof(record), " rsp=");
		length = fatal_append_hex(record, length, sizeof(record), rsp);
		length = fatal_append_text(record, length, sizeof(record), "\n");
		x86_terminal_dump_begin(X86_TERMINAL_DUMP_DIAGNOSTIC_NMI_SNAPSHOT);
		x86_terminal_dump_section("zero.dump.diagnostic.v1", record, length);
		x86_terminal_dump_stop(&stop);
		x86_terminal_dump_capture();
		x86_terminal_dump_stack(0, rsp, false);
		x86_terminal_dump_ring();
		x86_terminal_dump_end();
		x86_terminal_wait_reboot();
	}
	apic_fatal_stop_result_t stop = fatal_begin();
	char record[160];
	size_t length = 0;
	uint64_t rip = hardware_frame ? hardware_frame[0] : 0;
	uint64_t cs = hardware_frame ? hardware_frame[1] : 0;
	uint64_t rflags = hardware_frame ? hardware_frame[2] : 0;
	uint64_t rsp = hardware_frame ? hardware_frame[3] : 0;

	length = fatal_append_text(record, length, sizeof(record),
		"\nfatal-ist vector=");
	length = fatal_append_hex(record, length, sizeof(record), vector);
	length = fatal_append_text(record, length, sizeof(record), " error=");
	length = fatal_append_hex(record, length, sizeof(record), error_code);
	length = fatal_append_text(record, length, sizeof(record), " rip=");
	length = fatal_append_hex(record, length, sizeof(record), rip);
	length = fatal_append_text(record, length, sizeof(record), " cs=");
	length = fatal_append_hex(record, length, sizeof(record), cs);
	length = fatal_append_text(record, length, sizeof(record), " flags=");
	length = fatal_append_hex(record, length, sizeof(record), rflags);
	length = fatal_append_text(record, length, sizeof(record), " rsp=");
	length = fatal_append_hex(record, length, sizeof(record), rsp);
	length = fatal_append_text(record, length, sizeof(record), "\n");
	x86_terminal_dump_begin(X86_TERMINAL_DUMP_FATAL_IST);
	x86_terminal_dump_section("zero.dump.ist.v1", record, length);
	x86_terminal_dump_stop(&stop);
	x86_terminal_dump_capture();
	x86_terminal_dump_stack(0, rsp, false);
	x86_terminal_dump_ring();
	x86_terminal_dump_end();
	INTEGRATION_HOOK_PANIC_EXIT(emergency_serial_status());
	x86_terminal_wait_reboot();
}

[[noreturn]] static void fatal_kernel_exception(
		const struct intr_regs_frame *frame) {
	uintptr_t fault_address = 0;
	if(frame->vector == INTERRUPT_VECTOR_PAGE_FAULT)
		asm volatile("mov %%cr2, %0" : "=r"(fault_address));
	uintptr_t stack_pointer = interrupt_frame_stack_pointer(frame);
	x86_crash_capture_exception(frame, fault_address);
	apic_fatal_stop_result_t stop = fatal_begin();
	char record[1024];
	size_t length = 0;

	length = fatal_append_text(record, length, sizeof(record),
		"\nfatal-kernel vector=");
	length = fatal_append_hex(record, length, sizeof(record), frame->vector);
	length = fatal_append_text(record, length, sizeof(record), " error=");
	length = fatal_append_hex(record, length, sizeof(record), frame->error_code);
	length = fatal_append_text(record, length, sizeof(record), " rip=");
	length = fatal_append_hex(record, length, sizeof(record), frame->rip);
	length = fatal_append_text(record, length, sizeof(record), " cs=");
	length = fatal_append_hex(record, length, sizeof(record), frame->cs);
	length = fatal_append_text(record, length, sizeof(record), " flags=");
	length = fatal_append_hex(record, length, sizeof(record), frame->rflags);
	length = fatal_append_text(record, length, sizeof(record), " rsp=");
	length = fatal_append_hex(record, length, sizeof(record), stack_pointer);
	length = fatal_append_text(record, length, sizeof(record), " rbp=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.rbp);
	length = fatal_append_text(record, length, sizeof(record), " cr3=");
	length = fatal_append_hex(record, length, sizeof(record), frame->cr3);
	length = fatal_append_text(record, length, sizeof(record), " cr2=");
	length = fatal_append_hex(record, length, sizeof(record), fault_address);
	length = fatal_append_text(record, length, sizeof(record), " cpu=");
	length = fatal_append_hex(record, length, sizeof(record), per_cpu->apic_id);
	length = fatal_append_text(record, length, sizeof(record), " thread=");
	length = fatal_append_hex(record, length, sizeof(record),
		(uintptr_t)per_cpu->current_thread);
	length = fatal_append_text(record, length, sizeof(record), " stage=");
	length = fatal_append_hex(record, length, sizeof(record), atomic_load(
		&per_cpu->sched_transition_stage, ATOMIC_ACQUIRE));
	length = fatal_append_text(record, length, sizeof(record), "\nregs rax=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.rax);
	length = fatal_append_text(record, length, sizeof(record), " rbx=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.rbx);
	length = fatal_append_text(record, length, sizeof(record), " rcx=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.rcx);
	length = fatal_append_text(record, length, sizeof(record), " rdx=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.rdx);
	length = fatal_append_text(record, length, sizeof(record), " rsi=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.rsi);
	length = fatal_append_text(record, length, sizeof(record), " rdi=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.rdi);
	length = fatal_append_text(record, length, sizeof(record), " r8=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r8);
	length = fatal_append_text(record, length, sizeof(record), " r9=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r9);
	length = fatal_append_text(record, length, sizeof(record), " r10=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r10);
	length = fatal_append_text(record, length, sizeof(record), " r11=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r11);
	length = fatal_append_text(record, length, sizeof(record), " r12=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r12);
	length = fatal_append_text(record, length, sizeof(record), " r13=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r13);
	length = fatal_append_text(record, length, sizeof(record), " r14=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r14);
	length = fatal_append_text(record, length, sizeof(record), " r15=");
	length = fatal_append_hex(record, length, sizeof(record), frame->regs.r15);
	length = fatal_append_text(record, length, sizeof(record), "\n");

	x86_terminal_dump_begin(X86_TERMINAL_DUMP_FATAL_KERNEL_EXCEPTION);
	x86_terminal_dump_section("zero.dump.exception.v1", record, length);
	x86_terminal_dump_stop(&stop);
	x86_terminal_dump_capture();
	/* Local exception context remains available if remote CPU stop is incomplete. */
	x86_terminal_dump_stack(frame->regs.rbp, stack_pointer, true);
	x86_terminal_dump_ring();
	x86_terminal_dump_end();
	INTEGRATION_HOOK_PANIC_EXIT(emergency_serial_status());
	x86_terminal_wait_reboot();
}

/* Only recover faults against the user-side range published by user-copy. */
static bool recover_user_copy_page_fault(struct intr_regs_frame *frame) {
	uintptr_t recovery;
	uintptr_t from_begin = (uintptr_t)&copy_from_user_fault_begin;
	uintptr_t from_end = (uintptr_t)&copy_from_user_fault_end;
	uintptr_t to_begin = (uintptr_t)&copy_to_user_fault_begin;
	uintptr_t to_end = (uintptr_t)&copy_to_user_fault_end;
	if(frame->rip >= from_begin && frame->rip < from_end) {
		/* A kernel destination fault is not a user input error. */
		if(frame->error_code & BIT(1)) return false;
		recovery = (uintptr_t)&copy_from_user_fault_recovery;
	} else if(frame->rip >= to_begin && frame->rip < to_end) {
		/* A kernel source fault must remain fatal. */
		if(!(frame->error_code & BIT(1))) return false;
		recovery = (uintptr_t)&copy_to_user_fault_recovery;
	} else {
		return false;
	}
	if(atomic_load(&per_cpu->user_copy_state, ATOMIC_ACQUIRE) != 2)
		return false;

	uintptr_t fault_address;
	asm volatile("mov %%cr2, %0" : "=r"(fault_address));
	if(fault_address < per_cpu->user_copy_source_begin
			|| fault_address >= per_cpu->user_copy_source_end)
		return false;

	frame->rip = recovery;
	return true;
}

typedef enum {
	USER_RETURN_VALID,
	USER_RETURN_RETRY,
	USER_RETURN_INVALID,
} user_return_validation_t;

static user_return_validation_t user_return_frame_reserve(
		struct intr_regs_frame *frame) {
	uint32_t stage = atomic_load(
		&per_cpu->sched_transition_stage, ATOMIC_ACQUIRE);
	thread_t *thread = stage == CPU_SCHED_COMMIT
		? per_cpu->sched_next_thread : per_cpu->current_thread;
	if(stage != CPU_SCHED_OUTSIDE && stage != CPU_SCHED_COMMIT)
		return USER_RETURN_INVALID;
	if(!thread || !thread->process) return USER_RETURN_INVALID;
	if(thread->state != THREAD_RUNNING
			|| thread->running_cpu != per_cpu->apic_id)
		return USER_RETURN_INVALID;
	address_space_t *address_space = &thread->process->address_space;
	if(!address_space_try_reserve_user_return(address_space))
		return USER_RETURN_RETRY;
	/* DYING is terminal: no thread may regain user execution once exit starts. */
	if(process_state_load(thread->process) >= PROCESS_DYING) goto invalid;
	if(frame->cs != GDT_USER_CS_SELECTOR || frame->ss != GDT_USER_DS_SELECTOR)
		goto invalid;
	if(!address_space_user_range_allowed(frame->rip, 1) || frame->rsp == 0
			|| !address_space_user_range_allowed(frame->rsp - 1, 1))
		goto invalid;
	if(!address_space_user_access_ok_under_active_ref(
			address_space,
			frame->rip, USER_ACCESS_EXECUTE))
		goto invalid;
	if(!address_space_user_access_ok_under_active_ref(address_space,
			frame->rsp - 1, USER_ACCESS_WRITE))
		goto invalid;
	if(per_cpu->user_return_address_space)
		panic("intr: nested user-return reservation");
	per_cpu->user_return_address_space = address_space;
	per_cpu->user_fs_base = thread->user_fs_base;
	return USER_RETURN_VALID;

invalid:
	address_space_release_user_return(address_space);
	return USER_RETURN_INVALID;
}

static struct intr_regs_frame *validate_user_return(
		struct intr_regs_frame *frame) {
retry:
	per_cpu->user_fs_base = 0;
	frame->rflags &= ~RFLAGS_USER_FORBIDDEN;
	frame->rflags |= RFLAGS_USER_REQUIRED;
	user_return_validation_t validation = user_return_frame_reserve(frame);
	if(validation == USER_RETURN_VALID) return frame;

	/*
	 * A syscall may legitimately remove EXECUTE from its saved RIP mapping or
	 * WRITE from its saved RSP mapping.  That invalidates this process, not the
	 * kernel.  At CPU_SCHED_OUTSIDE the frame still belongs to current_thread,
	 * so retire the process and switch using the outer interrupt frame rather
	 * than attempting an iret that would fault in ring 0.
	 */
	uint32_t stage = atomic_load(
		&per_cpu->sched_transition_stage, ATOMIC_ACQUIRE);
	thread_t *thread = per_cpu->current_thread;
	if(stage == CPU_SCHED_OUTSIDE && thread && thread->process
			&& thread->running_cpu == per_cpu->apic_id) {
		if(validation == USER_RETURN_INVALID) {
			sched_process_exit_info(thread->process, &(process_exit_info_t) {
				.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT,
				.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_FAULT,
				.status = -EFAULT,
				.fault_instruction_pointer = frame->rip,
				.winning_thread_identity = thread->object.debug_id,
			}, (root_main_event_t){ .source = ROOT_MAIN_USER_FAULT,
				.status_known = true, .status = -EFAULT });
			sched_terminate_process_threads(thread->process);
		}
		if(validation == USER_RETURN_RETRY) {
			frame = sched_defer_user_return(frame);
			if(!interrupt_frame_from_user(frame)) return frame;
			goto retry;
		}
		return thread_exit_current_from_interrupt(frame,
			(root_main_event_t){ .source = ROOT_MAIN_PROCESS_DYING });
	}
	if(stage == CPU_SCHED_COMMIT) {
		thread = per_cpu->sched_next_thread;
		if(validation == USER_RETURN_INVALID && thread && thread->process) {
			sched_process_exit_info(thread->process, &(process_exit_info_t) {
				.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT,
				.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_FAULT,
				.status = -EFAULT,
				.fault_instruction_pointer = frame->rip,
				.winning_thread_identity = thread->object.debug_id,
			}, (root_main_event_t){ .source = ROOT_MAIN_USER_FAULT,
				.status_known = true, .status = -EFAULT });
			sched_terminate_process_threads(thread->process);
		}
		return sched_abort_user_commit(frame);
	}

	panic("intr: invalid return-to-user frame stage=%u", stage);
}

static void intr_set_gate(intr_gate_entry_t *entry,
													uintptr_t entry_point,
													uint16_t selector,
													uint8_t ist,
													uint8_t type) {
	entry->offset0 = (entry_point & 0xffff);
	entry->selector = selector;
	entry->ist = (ist & 7);
	entry->attributes = type;
	entry->offset1 = ((entry_point >> 16) & 0xffff);
	entry->offset2 = ((entry_point >> 32) & 0xffffffff);
	entry->reserved = 0;
}

int intr_register_handler(uint8_t vector, intr_handler_t handler, void *data) {
	if(!handler) return -EINVAL;

	irq_flags_t irq_flags = irq_spinlock_acquire(&intr_registration_lock);
	intr_entry_t *entry = &intr_entries[vector];

	if(atomic_load(&entry->handler, ATOMIC_RELAXED) || entry->unregistering) {
		irq_spinlock_release(&intr_registration_lock, irq_flags);
		return -EBUSY;
	}

	entry->data = data;
	entry->controller = NULL;
	entry->ctrl_data = 0;
	atomic_store(&entry->handler, handler, ATOMIC_RELEASE);
	irq_spinlock_release(&intr_registration_lock, irq_flags);
	return 0;
}

static int irq_register_mode(uint8_t vector, intr_handler_t handler,
		void *data, struct irq_controller *controller, uintptr_t ctrl_data,
		bool unmask) {
	if(!handler) return -EINVAL;
	irq_flags_t irq_flags = irq_spinlock_acquire(&intr_registration_lock);
	intr_entry_t *entry = &intr_entries[vector];
	if(atomic_load(&entry->handler, ATOMIC_RELAXED) || entry->unregistering
			|| entry->quarantined) {
		irq_spinlock_release(&intr_registration_lock, irq_flags);
		return -EBUSY;
	}
	entry->data = data;
	entry->controller = controller;
	entry->ctrl_data = ctrl_data;
	if(controller && controller->install) {
		controller->install(controller, ctrl_data, vector);
	}
	atomic_store(&entry->handler, handler, ATOMIC_RELEASE);
	if(unmask && controller && controller->unmask)
		controller->unmask(controller, ctrl_data, vector);
	irq_spinlock_release(&intr_registration_lock, irq_flags);
	return 0;
}

int irq_register(uint8_t vector, intr_handler_t handler, void *data,
		struct irq_controller *controller, uintptr_t ctrl_data) {
	return irq_register_mode(vector, handler, data, controller, ctrl_data, true);
}

int irq_register_masked(uint8_t vector, intr_handler_t handler, void *data,
		struct irq_controller *controller, uintptr_t ctrl_data) {
	return irq_register_mode(vector, handler, data, controller, ctrl_data, false);
}

int irq_unregister(uint8_t vector, intr_handler_t handler, void *data) {
	if(!handler) return -EINVAL;

	irq_flags_t irq_flags = irq_spinlock_acquire(&intr_registration_lock);
	intr_entry_t *entry = &intr_entries[vector];
	intr_handler_t installed = atomic_load(&entry->handler, ATOMIC_ACQUIRE);
	if(entry->data != data || (installed != handler
			&& !(entry->unregistering && installed == NULL))) {
		irq_spinlock_release(&intr_registration_lock, irq_flags);
		return -ENOENT;
	}

	if(!entry->unregistering) {
		entry->unregistering = true;
		if(entry->controller && entry->controller->mask)
			entry->controller->mask(entry->controller, entry->ctrl_data, vector);
		atomic_store(&entry->handler, NULL, ATOMIC_RELEASE);
	}
	irq_spinlock_release(&intr_registration_lock, irq_flags);

	/* Stale delivered vectors drain with no handler while the route stays masked. */
	if(atomic_load(&entry->active, ATOMIC_ACQUIRE) != 0) {
		sched_reschedule_all();
		return -EBUSY;
	}

	irq_flags = irq_spinlock_acquire(&intr_registration_lock);
	if(!entry->unregistering || entry->data != data
			|| atomic_load(&entry->handler, ATOMIC_ACQUIRE) != NULL) {
		irq_spinlock_release(&intr_registration_lock, irq_flags);
		return -ENOENT;
	}
	if(entry->controller && entry->controller->uninstall)
		entry->controller->uninstall(entry->controller, entry->ctrl_data, vector);
	entry->data = NULL;
	entry->controller = NULL;
	entry->ctrl_data = 0;
	entry->unregistering = false;
	entry->quarantined = true;
	irq_spinlock_release(&intr_registration_lock, irq_flags);
	return 0;
}

static int irq_set_masked(uint8_t vector, intr_handler_t handler, void *data,
		bool masked) {
	if(!handler) return -EINVAL;
	irq_flags_t flags = irq_spinlock_acquire(&intr_registration_lock);
	intr_entry_t *entry = &intr_entries[vector];
	if(atomic_load(&entry->handler, ATOMIC_ACQUIRE) != handler
			|| entry->data != data || entry->unregistering) {
		irq_spinlock_release(&intr_registration_lock, flags);
		return -ENOENT;
	}
	if(entry->controller) {
		if(masked && entry->controller->mask)
			entry->controller->mask(entry->controller, entry->ctrl_data, vector);
		if(!masked && entry->controller->unmask)
			entry->controller->unmask(entry->controller, entry->ctrl_data, vector);
	}
	irq_spinlock_release(&intr_registration_lock, flags);
	return 0;
}

int irq_mask(uint8_t vector, intr_handler_t handler, void *data) {
	return irq_set_masked(vector, handler, data, true);
}

int irq_unmask(uint8_t vector, intr_handler_t handler, void *data) {
	return irq_set_masked(vector, handler, data, false);
}

int intr_eoi_generation(uint8_t vector, uint64_t *generation) {
	if(!generation) return -EINVAL;
	*generation = atomic_load(&intr_entries[vector].eoi_generation,
		ATOMIC_ACQUIRE);
	return 0;
}

struct intr_regs_frame *intr_handler(struct intr_regs_frame *frame) {
	uint8_t vector = (uint8_t)frame->vector;
	bool exception_path = vector < INTERRUPT_VECTOR_EXTERNAL_BASE;
	bool guarded_kernel_exception = false;
	intr_entry_t *entry = &intr_entries[vector];
	if(vector == INTERRUPT_VECTOR_PAGE_FAULT
			&& interrupt_frame_from_kernel(frame)
			&& recover_user_copy_page_fault(frame))
		return frame;
	if(exception_path && !interrupt_frame_from_user(frame)
			&& atomic_fetch_add(&per_cpu->exception_active, 1,
			ATOMIC_ACQ_REL) != 0) {
		fatal_kernel_exception(frame);
	}
	guarded_kernel_exception = exception_path
		&& !interrupt_frame_from_user(frame);

	atomic_fetch_add(&entry->active, 1, ATOMIC_ACQ_REL);
	intr_handler_t handler = atomic_load(&entry->handler, ATOMIC_ACQUIRE);
	if(handler) {
		void *handler_data = entry->data;
		struct irq_controller *controller = entry->controller;
		uintptr_t ctrl_data = entry->ctrl_data;
		uint32_t previous_vector = per_cpu->interrupt_dispatch_vector;
		uint32_t previous_depth = per_cpu->interrupt_dispatch_depth;
		per_cpu->interrupt_dispatch_vector = vector;
		per_cpu->interrupt_dispatch_depth = previous_depth + 1;
		frame = handler(frame, handler_data);
		per_cpu->interrupt_dispatch_depth = previous_depth;
		per_cpu->interrupt_dispatch_vector = previous_vector;
		if(!frame) panic("intr: handler returned no resume frame");

		if(controller && controller->ack)
			controller->ack(controller, ctrl_data, vector);
		if(vector >= INTERRUPT_VECTOR_EXTERNAL_BASE
				&& vector != APIC_SPURIOUS_VECTOR) {
			apic_write32(APIC_REG_EOI, 0);
			atomic_fetch_add(&entry->eoi_generation, 1, ATOMIC_ACQ_REL);
		}
		uint32_t active = atomic_sub_fetch(&entry->active, 1, ATOMIC_RELEASE);
		if(active == 0 && entry->unregistering) sched_reschedule_all();
		if(interrupt_frame_from_user(frame)) frame = validate_user_return(frame);
		if(guarded_kernel_exception)
			atomic_store(&per_cpu->exception_active, 0, ATOMIC_RELEASE);

		return frame;
	}
	/* IRQ 卸载与硬件 mask 之间仍可能有已投递向量，只需 EOI。 */
	if(vector >= INTERRUPT_VECTOR_EXTERNAL_BASE) {
		if(vector != APIC_SPURIOUS_VECTOR) {
			apic_write32(APIC_REG_EOI, 0);
			atomic_fetch_add(&entry->eoi_generation, 1, ATOMIC_ACQ_REL);
		}
		uint32_t active = atomic_sub_fetch(&entry->active, 1, ATOMIC_RELEASE);
		if(active == 0 && entry->unregistering) sched_reschedule_all();
		return frame;
	}
	uint32_t active = atomic_sub_fetch(&entry->active, 1, ATOMIC_RELEASE);
	if(active == 0 && entry->unregistering) sched_reschedule_all();

	thread_t *thread = per_cpu->current_thread;
	if(interrupt_frame_from_user(frame) && thread && thread->process) {
		uintptr_t fault_address = 0;
		if(vector == INTERRUPT_VECTOR_PAGE_FAULT)
			asm volatile("mov %%cr2, %0" : "=r"(fault_address));
		sched_process_exit_info(thread->process, &(process_exit_info_t) {
			.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT,
			.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_FAULT,
			.fault_vector = vector,
			.status = -(int64_t)vector,
			.winning_thread_identity = thread->object.debug_id,
			.fault_address = fault_address,
			.fault_instruction_pointer = frame->rip,
		}, (root_main_event_t){ .source = ROOT_MAIN_USER_FAULT,
			.status_known = true, .status = -(int64_t)vector });
		sched_terminate_process_threads(thread->process);
		atomic_store(&per_cpu->exception_active, 0, ATOMIC_RELEASE);
		return thread_exit_current_from_interrupt(frame,
			(root_main_event_t){ .source = ROOT_MAIN_USER_FAULT,
				.status_known = true, .status = -(int64_t)vector });
	}

	fatal_kernel_exception(frame);
}

void intr_init() {
	page_t *page = buddy_alloc(ZONE_NORMAL, 0);
	if(!page) panic("intr: failed to alloc page for IDT");

	idt = (intr_gate_entry_t *)vmem_higher_half_from_page(page);
	memset(idt, 0, MEM_4K);

	uintptr_t fn = 0;

#define INTR_GATE_SET(n, use_trap_gate)                                        \
	__asm__ volatile("leaq intr_entry_" #n "(%%rip), %0;" : "=r"(fn));           \
	intr_set_gate(&idt[0x##n], fn, GDT_KERNEL_CS_SELECTOR, 0, \
		(use_trap_gate) ? IDT_KERNEL_TRAP_GATE : IDT_KERNEL_INTERRUPT_GATE)

	INTR_GATE_SET(00, false);
	INTR_GATE_SET(01, false);
	INTR_GATE_SET(02, false);
	INTR_GATE_SET(03, true);
	INTR_GATE_SET(04, true);
	INTR_GATE_SET(05, false);
	INTR_GATE_SET(06, false);
	INTR_GATE_SET(07, false);
	INTR_GATE_SET(08, false);
	INTR_GATE_SET(0a, false);
	INTR_GATE_SET(0b, false);
	INTR_GATE_SET(0c, false);
	INTR_GATE_SET(0d, false);
	INTR_GATE_SET(0e, false);
	INTR_GATE_SET(10, false);
	INTR_GATE_SET(11, false);
	INTR_GATE_SET(12, false);
	INTR_GATE_SET(13, false);
	INTR_GATE_SET(14, false);
	INTR_GATE_SET(15, false);
	INTR_GATE_SET(16, false);
	INTR_GATE_SET(17, false);
	INTR_GATE_SET(18, false);
	INTR_GATE_SET(19, false);
	INTR_GATE_SET(1a, false);
	INTR_GATE_SET(1b, false);
	INTR_GATE_SET(1c, false);
	INTR_GATE_SET(1d, false);
	INTR_GATE_SET(1e, false);
	INTR_GATE_SET(1f, false);
	INTR_GATE_SET(20, false);
	INTR_GATE_SET(21, false);
	INTR_GATE_SET(22, false);
	INTR_GATE_SET(23, false);
	INTR_GATE_SET(24, false);
	INTR_GATE_SET(25, false);
	INTR_GATE_SET(26, false);
	INTR_GATE_SET(27, false);
	INTR_GATE_SET(28, false);
	INTR_GATE_SET(29, false);
	INTR_GATE_SET(2a, false);
	INTR_GATE_SET(2b, false);
	INTR_GATE_SET(2c, false);
	INTR_GATE_SET(2d, false);
	INTR_GATE_SET(2e, false);
	INTR_GATE_SET(2f, false);
	INTR_GATE_SET(30, false);
	INTR_GATE_SET(31, false);
	INTR_GATE_SET(32, false);
	INTR_GATE_SET(33, false);
	INTR_GATE_SET(34, false);
	INTR_GATE_SET(35, false);
	INTR_GATE_SET(36, false);
	INTR_GATE_SET(37, false);
	INTR_GATE_SET(38, false);
	INTR_GATE_SET(39, false);
	INTR_GATE_SET(3a, false);
	INTR_GATE_SET(3b, false);
	INTR_GATE_SET(3c, false);
	INTR_GATE_SET(3d, false);
	INTR_GATE_SET(3e, false);
	INTR_GATE_SET(3f, false);
	INTR_GATE_SET(40, false);
	INTR_GATE_SET(41, false);
	INTR_GATE_SET(42, false);
	INTR_GATE_SET(43, false);
	INTR_GATE_SET(44, false);
	INTR_GATE_SET(45, false);
	INTR_GATE_SET(46, false);
	INTR_GATE_SET(47, false);
	INTR_GATE_SET(48, false);
	INTR_GATE_SET(49, false);
	INTR_GATE_SET(4a, false);
	INTR_GATE_SET(4b, false);
	INTR_GATE_SET(4c, false);
	INTR_GATE_SET(4d, false);
	INTR_GATE_SET(4e, false);
	INTR_GATE_SET(4f, false);
	INTR_GATE_SET(50, false);
	INTR_GATE_SET(51, false);
	INTR_GATE_SET(52, false);
	INTR_GATE_SET(53, false);
	INTR_GATE_SET(54, false);
	INTR_GATE_SET(55, false);
	INTR_GATE_SET(56, false);
	INTR_GATE_SET(57, false);
	INTR_GATE_SET(58, false);
	INTR_GATE_SET(59, false);
	INTR_GATE_SET(5a, false);
	INTR_GATE_SET(5b, false);
	INTR_GATE_SET(5c, false);
	INTR_GATE_SET(5d, false);
	INTR_GATE_SET(5e, false);
	INTR_GATE_SET(5f, false);
	INTR_GATE_SET(60, false);
	INTR_GATE_SET(61, false);
	INTR_GATE_SET(62, false);
	INTR_GATE_SET(63, false);
	INTR_GATE_SET(64, false);
	INTR_GATE_SET(65, false);
	INTR_GATE_SET(66, false);
	INTR_GATE_SET(67, false);
	INTR_GATE_SET(68, false);
	INTR_GATE_SET(69, false);
	INTR_GATE_SET(6a, false);
	INTR_GATE_SET(6b, false);
	INTR_GATE_SET(6c, false);
	INTR_GATE_SET(6d, false);
	INTR_GATE_SET(6e, false);
	INTR_GATE_SET(6f, false);
	INTR_GATE_SET(70, false);
	INTR_GATE_SET(71, false);
	INTR_GATE_SET(72, false);
	INTR_GATE_SET(73, false);
	INTR_GATE_SET(74, false);
	INTR_GATE_SET(75, false);
	INTR_GATE_SET(76, false);
	INTR_GATE_SET(77, false);
	INTR_GATE_SET(78, false);
	INTR_GATE_SET(79, false);
	INTR_GATE_SET(7a, false);
	INTR_GATE_SET(7b, false);
	INTR_GATE_SET(7c, false);
	INTR_GATE_SET(7d, false);
	INTR_GATE_SET(7e, false);
	INTR_GATE_SET(7f, false);
	INTR_GATE_SET(80, false);
	INTR_GATE_SET(81, false);
	INTR_GATE_SET(82, false);
	INTR_GATE_SET(83, false);
	INTR_GATE_SET(84, false);
	INTR_GATE_SET(85, false);
	INTR_GATE_SET(86, false);
	INTR_GATE_SET(87, false);
	INTR_GATE_SET(88, false);
	INTR_GATE_SET(89, false);
	INTR_GATE_SET(8a, false);
	INTR_GATE_SET(8b, false);
	INTR_GATE_SET(8c, false);
	INTR_GATE_SET(8d, false);
	INTR_GATE_SET(8e, false);
	INTR_GATE_SET(8f, false);
	INTR_GATE_SET(90, false);
	INTR_GATE_SET(91, false);
	INTR_GATE_SET(92, false);
	INTR_GATE_SET(93, false);
	INTR_GATE_SET(94, false);
	INTR_GATE_SET(95, false);
	INTR_GATE_SET(96, false);
	INTR_GATE_SET(97, false);
	INTR_GATE_SET(98, false);
	INTR_GATE_SET(99, false);
	INTR_GATE_SET(9a, false);
	INTR_GATE_SET(9b, false);
	INTR_GATE_SET(9c, false);
	INTR_GATE_SET(9d, false);
	INTR_GATE_SET(9e, false);
	INTR_GATE_SET(9f, false);
	INTR_GATE_SET(a0, false);
	INTR_GATE_SET(a1, false);
	INTR_GATE_SET(a2, false);
	INTR_GATE_SET(a3, false);
	INTR_GATE_SET(a4, false);
	INTR_GATE_SET(a5, false);
	INTR_GATE_SET(a6, false);
	INTR_GATE_SET(a7, false);
	INTR_GATE_SET(a8, false);
	INTR_GATE_SET(a9, false);
	INTR_GATE_SET(aa, false);
	INTR_GATE_SET(ab, false);
	INTR_GATE_SET(ac, false);
	INTR_GATE_SET(ad, false);
	INTR_GATE_SET(ae, false);
	INTR_GATE_SET(af, false);
	INTR_GATE_SET(b0, false);
	INTR_GATE_SET(b1, false);
	INTR_GATE_SET(b2, false);
	INTR_GATE_SET(b3, false);
	INTR_GATE_SET(b4, false);
	INTR_GATE_SET(b5, false);
	INTR_GATE_SET(b6, false);
	INTR_GATE_SET(b7, false);
	INTR_GATE_SET(b8, false);
	INTR_GATE_SET(b9, false);
	INTR_GATE_SET(ba, false);
	INTR_GATE_SET(bb, false);
	INTR_GATE_SET(bc, false);
	INTR_GATE_SET(bd, false);
	INTR_GATE_SET(be, false);
	INTR_GATE_SET(bf, false);
	INTR_GATE_SET(c0, false);
	INTR_GATE_SET(c1, false);
	INTR_GATE_SET(c2, false);
	INTR_GATE_SET(c3, false);
	INTR_GATE_SET(c4, false);
	INTR_GATE_SET(c5, false);
	INTR_GATE_SET(c6, false);
	INTR_GATE_SET(c7, false);
	INTR_GATE_SET(c8, false);
	INTR_GATE_SET(c9, false);
	INTR_GATE_SET(ca, false);
	INTR_GATE_SET(cb, false);
	INTR_GATE_SET(cc, false);
	INTR_GATE_SET(cd, false);
	INTR_GATE_SET(ce, false);
	INTR_GATE_SET(cf, false);
	INTR_GATE_SET(d0, false);
	INTR_GATE_SET(d1, false);
	INTR_GATE_SET(d2, false);
	INTR_GATE_SET(d3, false);
	INTR_GATE_SET(d4, false);
	INTR_GATE_SET(d5, false);
	INTR_GATE_SET(d6, false);
	INTR_GATE_SET(d7, false);
	INTR_GATE_SET(d8, false);
	INTR_GATE_SET(d9, false);
	INTR_GATE_SET(da, false);
	INTR_GATE_SET(db, false);
	INTR_GATE_SET(dc, false);
	INTR_GATE_SET(dd, false);
	INTR_GATE_SET(de, false);
	INTR_GATE_SET(df, false);
	INTR_GATE_SET(e0, false);
	INTR_GATE_SET(e1, false);
	INTR_GATE_SET(e2, false);
	INTR_GATE_SET(e3, false);
	INTR_GATE_SET(e4, false);
	INTR_GATE_SET(e5, false);
	INTR_GATE_SET(e6, false);
	INTR_GATE_SET(e7, false);
	INTR_GATE_SET(e8, false);
	INTR_GATE_SET(e9, false);
	INTR_GATE_SET(ea, false);
	INTR_GATE_SET(eb, false);
	INTR_GATE_SET(ec, false);
	INTR_GATE_SET(ed, false);
	INTR_GATE_SET(ee, false);
	INTR_GATE_SET(ef, false);
	INTR_GATE_SET(f0, false);
	INTR_GATE_SET(f1, false);
	INTR_GATE_SET(f2, false);
	INTR_GATE_SET(f3, false);
	INTR_GATE_SET(f4, false);
	INTR_GATE_SET(f5, false);
	INTR_GATE_SET(f6, false);
	INTR_GATE_SET(f7, false);
	INTR_GATE_SET(f8, false);
	INTR_GATE_SET(f9, false);
	INTR_GATE_SET(fa, false);
	INTR_GATE_SET(fb, false);
	INTR_GATE_SET(fc, false);
	INTR_GATE_SET(fd, false);
	INTR_GATE_SET(fe, false);
	INTR_GATE_SET(ff, false);
	idt[SYSCALL_VECTOR].attributes = IDT_USER_INTERRUPT_GATE;
	idt[INTERRUPT_VECTOR_DOUBLE_FAULT].ist = IST_INDEX_DOUBLE_FAULT;
	idt[INTERRUPT_VECTOR_NMI].ist = IST_INDEX_NMI;
	idt[INTERRUPT_VECTOR_MACHINE_CHECK].ist = IST_INDEX_MACHINE_CHECK;

#undef INTR_GATE_SET
}

void intr_load_idt() {
	struct __packed {
		uint16_t limit;
		uintptr_t base;
	} idtr = {
			.limit = 0xfff,
			.base = (uintptr_t)idt,
	};

	__asm__ volatile("lidt %0" : : "m"(idtr));
}
