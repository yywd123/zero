#include <kernel/cpu.h>
#include <kernel/fatal_capture.h>

#include <utils/atomic.h>
#include <utils/memutils.h>

#define X86_CRASH_SLOT_WRITING UINT64_C(1)
#define X86_CRASH_SLOT_COMMITTED UINT64_C(2)

bool x86_crash_slot_publish(x86_crash_slot_t *slot,
		const x86_crash_record_t *record) {
	if(!slot || !record) return false;
	uint64_t expected = 0;
	if(!atomic_compare_exchange_strong(&slot->begin_commit, &expected,
			X86_CRASH_SLOT_WRITING, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return false;
	atomic_store(&slot->end_commit, X86_CRASH_SLOT_WRITING, ATOMIC_RELAXED);
	memcpy(&slot->record, record, sizeof(*record));
	atomic_store(&slot->end_commit, X86_CRASH_SLOT_COMMITTED, ATOMIC_RELEASE);
	atomic_store(&slot->begin_commit, X86_CRASH_SLOT_COMMITTED, ATOMIC_RELEASE);
	return true;
}

bool x86_crash_slot_snapshot(const x86_crash_slot_t *slot,
		x86_crash_record_t *record) {
	return x86_crash_slot_snapshot_state(slot, record)
		== X86_CRASH_SLOT_COMMITTED;
}

x86_crash_slot_state_t x86_crash_slot_snapshot_state(
		const x86_crash_slot_t *slot, x86_crash_record_t *record) {
	if(!slot || !record) return X86_CRASH_SLOT_MISSING;
	uint64_t before = atomic_load(&slot->begin_commit, ATOMIC_ACQUIRE);
	uint64_t end = atomic_load(&slot->end_commit, ATOMIC_ACQUIRE);
	if(before == 0 && end == 0) return X86_CRASH_SLOT_MISSING;
	if(before != X86_CRASH_SLOT_COMMITTED
			|| end != X86_CRASH_SLOT_COMMITTED)
		return X86_CRASH_SLOT_ACTIVE;
	memcpy(record, &slot->record, sizeof(*record));
	uint64_t after = atomic_load(&slot->begin_commit, ATOMIC_ACQUIRE);
	return before == after ? X86_CRASH_SLOT_COMMITTED : X86_CRASH_SLOT_ACTIVE;
}

static uint64_t x86_crash_read_cr3(void) {
	uint64_t cr3;
	asm volatile("mov %%cr3, %0" : "=r"(cr3));
	return cr3;
}

void x86_crash_capture_ist(uint64_t vector, uint64_t error_code,
		const struct regs_block *regs, const uint64_t *hardware_frame) {
	x86_crash_record_t record = {
		.source = X86_CRASH_SOURCE_IST,
		.flags = X86_CRASH_VALID_GPRS | X86_CRASH_VALID_RSP
			| X86_CRASH_VALID_SS | X86_CRASH_VALID_CR3 | X86_CRASH_FROM_IST,
		.apic_id = per_cpu->apic_id,
		.vector = vector,
		.error_code = error_code,
		.cr3 = x86_crash_read_cr3(),
	};
	if(regs) record.regs = *regs;
	if(hardware_frame) {
		record.rip = hardware_frame[0];
		record.cs = hardware_frame[1];
		record.rflags = hardware_frame[2];
		record.rsp = hardware_frame[3];
		record.ss = hardware_frame[4];
		if(SELECTOR_PRIVILEGE(record.cs) == PRIVILEGE_LEVEL_USER)
			record.flags |= X86_CRASH_FROM_USER;
	}
	(void)x86_crash_slot_publish((x86_crash_slot_t *)&per_cpu->crash_slot,
		&record);
}

void x86_crash_capture_exception(const struct intr_regs_frame *frame,
		uint64_t fault_address) {
	if(!frame) return;
	x86_crash_record_t record = {
		.source = X86_CRASH_SOURCE_EXCEPTION,
		.flags = X86_CRASH_VALID_GPRS | X86_CRASH_VALID_RBP
			| X86_CRASH_VALID_RSP | X86_CRASH_VALID_CR3,
		.apic_id = per_cpu->apic_id,
		.vector = frame->vector,
		.error_code = frame->error_code,
		.regs = frame->regs,
		.rip = frame->rip,
		.cs = frame->cs,
		.rflags = frame->rflags,
		.rsp = interrupt_frame_stack_pointer(frame),
		.cr3 = frame->cr3,
	};
	if(frame->vector == INTERRUPT_VECTOR_PAGE_FAULT) {
		record.flags |= X86_CRASH_VALID_CR2;
		record.cr2 = fault_address;
	}
	if(interrupt_frame_from_user(frame)) {
		record.flags |= X86_CRASH_FROM_USER | X86_CRASH_VALID_SS;
		record.ss = frame->ss;
	}
	(void)x86_crash_slot_publish((x86_crash_slot_t *)&per_cpu->crash_slot,
		&record);
}

void x86_crash_capture_panic(cpu_t *cpu, uintptr_t rip, uintptr_t rsp,
		uintptr_t rbp, uintptr_t cr3) {
	if(!cpu) return;
	x86_crash_record_t record = {
		.source = X86_CRASH_SOURCE_PANIC,
		.flags = X86_CRASH_VALID_RBP | X86_CRASH_VALID_RSP
			| X86_CRASH_VALID_CR3,
		.apic_id = cpu->apic_id,
		.regs.rbp = rbp,
		.rip = rip,
		.rsp = rsp,
		.cr3 = cr3,
	};
	(void)x86_crash_slot_publish(&cpu->crash_slot, &record);
}
