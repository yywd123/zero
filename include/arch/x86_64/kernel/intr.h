#pragma once

#define SELECTOR_PRIVILEGE_MASK 0x3
#define PRIVILEGE_LEVEL_KERNEL 0
#define PRIVILEGE_LEVEL_USER 3
#define SELECTOR_PRIVILEGE(selector) ((selector) & SELECTOR_PRIVILEGE_MASK)

#define INTERRUPT_VECTOR_NMI 0x02
#define INTERRUPT_VECTOR_INVALID_OPCODE 0x06
#define INTERRUPT_VECTOR_DOUBLE_FAULT 0x08
#define INTERRUPT_VECTOR_GENERAL_PROTECTION 0x0d
#define INTERRUPT_VECTOR_PAGE_FAULT 0x0e
#define INTERRUPT_VECTOR_MACHINE_CHECK 0x12
#define INTERRUPT_VECTOR_CONTROL_PROTECTION 0x15
#define INTERRUPT_VECTOR_VMM_COMMUNICATION 0x1d
#define INTERRUPT_VECTOR_SECURITY 0x1e
#define INTERRUPT_VECTOR_APIC_TIMER 0x20
#define INTERRUPT_VECTOR_SYSCALL 0x80
#define INTERRUPT_VECTOR_SCHED_YIELD 0x82
#define INTERRUPT_VECTOR_SCHED_RESCHEDULE 0x83
#define INTERRUPT_VECTOR_TLB_SHOOTDOWN 0x84
#define INTERRUPT_VECTOR_EXTERNAL_BASE 0x20

#define RFLAGS_RESERVED_ONE BIT(1)
#define RFLAGS_INTERRUPT_ENABLE BIT(9)
#define RFLAGS_IO_PRIVILEGE_MASK (BIT(12) | BIT(13))
#define RFLAGS_NESTED_TASK BIT(14)
#define RFLAGS_VIRTUAL_8086 BIT(17)
#define RFLAGS_USER_REQUIRED (RFLAGS_RESERVED_ONE | RFLAGS_INTERRUPT_ENABLE)
#define RFLAGS_USER_FORBIDDEN \
	(RFLAGS_IO_PRIVILEGE_MASK | RFLAGS_NESTED_TASK | RFLAGS_VIRTUAL_8086)

#define IDT_GATE_TYPE_INTERRUPT 0x0e
#define IDT_GATE_TYPE_TRAP 0x0f
#define IDT_GATE_PRESENT BIT(7)
#define IDT_GATE_DPL_SHIFT 5
#define IDT_GATE_DPL(level) ((level) << IDT_GATE_DPL_SHIFT)
#define IDT_KERNEL_INTERRUPT_GATE \
	(IDT_GATE_PRESENT | IDT_GATE_DPL(PRIVILEGE_LEVEL_KERNEL) | IDT_GATE_TYPE_INTERRUPT)
#define IDT_KERNEL_TRAP_GATE \
	(IDT_GATE_PRESENT | IDT_GATE_DPL(PRIVILEGE_LEVEL_KERNEL) | IDT_GATE_TYPE_TRAP)
#define IDT_USER_INTERRUPT_GATE \
	(IDT_GATE_PRESENT | IDT_GATE_DPL(PRIVILEGE_LEVEL_USER) | IDT_GATE_TYPE_INTERRUPT)

#define FXSAVE_AREA_SIZE 512
#define FXSAVE_AREA_ALIGNMENT 16
#define FXSAVE_FCW_OFFSET 0
#define FXSAVE_MXCSR_OFFSET 24
#define FXSAVE_FCW_INITIAL_VALUE 0x037f
#define MXCSR_INITIAL_VALUE 0x1f80
#define INTERRUPT_FRAME_PREFIX_SIZE 16
#define INTERRUPT_CALL_SCRATCH_SIZE 128
#define HARDWARE_FRAME_CS_OFFSET 24
#define INITIAL_THREAD_RFLAGS RFLAGS_USER_REQUIRED

#ifndef __ASSEMBLER__

struct __packed regs_block {
	uint64_t rax;
	uint64_t rbx;
	uint64_t rcx;
	uint64_t rdx;
	uint64_t rsi;
	uint64_t rdi;
	uint64_t rbp;
	uint64_t r8;
	uint64_t r9;
	uint64_t r10;
	uint64_t r11;
	uint64_t r12;
	uint64_t r13;
	uint64_t r14;
	uint64_t r15;
};

struct __packed intr_regs_frame {
	uint64_t cr3;
	uint8_t *fx_state;
	struct regs_block regs;

	uint64_t vector;
	uint64_t error_code;

	uint64_t rip;
	uint64_t cs;
	uint64_t rflags;
	uint64_t rsp;
	uint64_t ss;
};

/* intr.S relies on this prefix matching vector/error/RIP/CS exactly. */
static_assert(offsetof(struct intr_regs_frame, vector) == 136);
static_assert(offsetof(struct intr_regs_frame, error_code) == 144);
static_assert(offsetof(struct intr_regs_frame, rip) == 152);
static_assert(offsetof(struct intr_regs_frame, cs) == 160);
static_assert(offsetof(struct intr_regs_frame, cs)
	- offsetof(struct intr_regs_frame, vector) == HARDWARE_FRAME_CS_OFFSET);

static inline bool interrupt_frame_from_user(const struct intr_regs_frame *frame) {
	return SELECTOR_PRIVILEGE(frame->cs) == PRIVILEGE_LEVEL_USER;
}

static inline bool interrupt_frame_from_kernel(const struct intr_regs_frame *frame) {
	return SELECTOR_PRIVILEGE(frame->cs) == PRIVILEGE_LEVEL_KERNEL;
}

/* CPL0-to-CPL0 entries do not contain hardware RSP/SS slots. */
static inline uintptr_t interrupt_frame_stack_pointer(
		const struct intr_regs_frame *frame) {
	return interrupt_frame_from_user(frame)
		? frame->rsp : (uintptr_t)&frame->rsp;
}

void intr_load_idt(void);
void arch_fatal_ist_entry(uint64_t vector, uint64_t error_code,
	const uint64_t *hardware_frame, const struct regs_block *regs);

#endif
