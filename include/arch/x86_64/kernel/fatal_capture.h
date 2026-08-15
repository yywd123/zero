#pragma once

#include <kernel/intr.h>

struct cpu_t;

typedef enum x86_crash_source {
	X86_CRASH_SOURCE_IST = 1,
	X86_CRASH_SOURCE_EXCEPTION = 2,
	X86_CRASH_SOURCE_PANIC = 3,
} x86_crash_source_t;

enum {
	X86_CRASH_VALID_GPRS = BIT(0),
	X86_CRASH_VALID_RBP = BIT(1),
	X86_CRASH_VALID_RSP = BIT(2),
	X86_CRASH_VALID_SS = BIT(3),
	X86_CRASH_VALID_CR2 = BIT(4),
	X86_CRASH_VALID_CR3 = BIT(5),
	X86_CRASH_FROM_USER = BIT(6),
	X86_CRASH_FROM_IST = BIT(7),
};

typedef struct x86_crash_record {
	uint32_t source;
	uint32_t flags;
	uint32_t apic_id;
	uint32_t vector;
	uint64_t error_code;
	struct regs_block regs;
	uint64_t rip;
	uint64_t cs;
	uint64_t rflags;
	uint64_t rsp;
	uint64_t ss;
	uint64_t cr2;
	uint64_t cr3;
} x86_crash_record_t;

typedef struct x86_crash_slot {
	volatile uint64_t begin_commit;
	x86_crash_record_t record;
	volatile uint64_t end_commit;
} x86_crash_slot_t;

typedef enum x86_crash_slot_state {
	X86_CRASH_SLOT_MISSING = 0,
	X86_CRASH_SLOT_ACTIVE = 1,
	X86_CRASH_SLOT_COMMITTED = 2,
} x86_crash_slot_state_t;

bool x86_crash_slot_publish(x86_crash_slot_t *slot,
	const x86_crash_record_t *record);
bool x86_crash_slot_snapshot(const x86_crash_slot_t *slot,
	x86_crash_record_t *record);
x86_crash_slot_state_t x86_crash_slot_snapshot_state(
	const x86_crash_slot_t *slot, x86_crash_record_t *record);
void x86_crash_capture_ist(uint64_t vector, uint64_t error_code,
	const struct regs_block *regs, const uint64_t *hardware_frame);
void x86_crash_capture_exception(const struct intr_regs_frame *frame,
	uint64_t fault_address);
void x86_crash_capture_panic(struct cpu_t *cpu, uintptr_t rip, uintptr_t rsp,
	uintptr_t rbp, uintptr_t cr3);
