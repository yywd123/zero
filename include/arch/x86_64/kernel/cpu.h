#pragma once

#include <kernel/intr.h>

#define CPU_ENABLED BIT(0)
#define CPU_ONLINE BIT(1)
#define CPU_STARTED BIT(2)
#define CPU_DIAG_READY BIT(3)
#define CPU_BSP BIT(63)
#define CPU_USABLE_FLAGS (CPU_ENABLED | CPU_ONLINE)

#define CPU_IST_STACK_ORDER (2)

#define IST_INDEX_DOUBLE_FAULT 1
#define IST_INDEX_NMI 2
#define IST_INDEX_MACHINE_CHECK 3

#define CPU_ACTIVE_PGD_OFFSET 24
#define CPU_ADDRESS_SPACE_STATE_OFFSET 32
#define CPU_SCHED_NEXT_THREAD_OFFSET 40
#define CPU_CURRENT_THREAD_OFFSET 48
#define CPU_SCHED_NEXT_ADDRESS_SPACE_OFFSET 56
#define CPU_ACTIVE_ADDRESS_SPACE_OFFSET 64
#define CPU_SCHED_PREV_ADDRESS_SPACE_OFFSET 72
#define CPU_SWITCH_GENERATION_OFFSET 80
#define CPU_SCHED_PREV_THREAD_OFFSET 88
#define CPU_USER_RETURN_ADDRESS_SPACE_OFFSET 96
#define CPU_USER_FS_BASE_OFFSET 104
#define CPU_SCHED_TRANSITION_STAGE_OFFSET 436
#define CPU_FATAL_IST_ACTIVE_OFFSET 1628
#define ADDRESS_SPACE_ACTIVE_REFS_OFFSET 0
#define ADDRESS_SPACE_USER_RETURN_GATE_OFFSET 4

#define CPU_AS_KERNEL 0
#define CPU_AS_SWITCHING 1
#define CPU_AS_USER 2

#define CPU_SCHED_OUTSIDE 0
#define CPU_SCHED_PREPARE 1
#define CPU_SCHED_PICK 2
#define CPU_SCHED_COMMIT 3

#define GDT_KERNEL_CS_IDX (1)
#define GDT_USER_CS_IDX (2)
#define GDT_USER_DS_IDX (3)
#define GDT_TSS_IDX (4)

#ifndef __ASSEMBLER__

#include <kernel/fatal_capture.h>
#include <utils/list.h>
#include <utils/atomic.h>
#include <kernel/paging.h>

#define GDT_SELECTOR(index, privilege) \
	(((index) << 3) | ((privilege) & SELECTOR_PRIVILEGE_MASK))
#define GDT_KERNEL_CS_SELECTOR \
	GDT_SELECTOR(GDT_KERNEL_CS_IDX, PRIVILEGE_LEVEL_KERNEL)
#define GDT_USER_CS_SELECTOR \
	GDT_SELECTOR(GDT_USER_CS_IDX, PRIVILEGE_LEVEL_USER)
#define GDT_USER_DS_SELECTOR \
	GDT_SELECTOR(GDT_USER_DS_IDX, PRIVILEGE_LEVEL_USER)

#define GDT_DESCRIPTOR_PRESENT BIT(47)
#define GDT_DESCRIPTOR_DPL_SHIFT 45
#define GDT_DESCRIPTOR_CODE_OR_DATA BIT(44)
#define GDT_DESCRIPTOR_EXECUTABLE BIT(43)
#define GDT_DESCRIPTOR_DATA_WRITABLE BIT(41)
#define GDT_DESCRIPTOR_LONG_MODE BIT(53)
#define GDT_DESCRIPTOR_DPL(level) \
	(((uint64_t)(level) & SELECTOR_PRIVILEGE_MASK) << GDT_DESCRIPTOR_DPL_SHIFT)
#define GDT_SYSTEM_TYPE_TSS_AVAILABLE 0x9

#define MAKE_GDT_CS64_ENTRY(dpl) \
	(GDT_DESCRIPTOR_LONG_MODE | GDT_DESCRIPTOR_PRESENT | GDT_DESCRIPTOR_DPL(dpl) \
		| GDT_DESCRIPTOR_CODE_OR_DATA | GDT_DESCRIPTOR_EXECUTABLE)
#define MAKE_GDT_DS64_ENTRY(dpl) \
	(GDT_DESCRIPTOR_PRESENT | GDT_DESCRIPTOR_DPL(dpl) \
		| GDT_DESCRIPTOR_CODE_OR_DATA | GDT_DESCRIPTOR_DATA_WRITABLE)

#define PERCPU_MAX_SIZE (0x1000)
#define LOCKDEP_MAX_HELD 16

typedef struct __packed {
	uint32_t reserved0;
	uintptr_t rsp[3];
	uint64_t reserved1;
	uintptr_t ist[7];
	uint64_t reserved2;
	uint16_t reserved3;
	uint16_t iopb;
} tss_t;

struct thread;
struct intr_regs_frame;
struct address_space;

typedef struct cpu_t {
	list_node_t node;
	struct cpu_t *self;
	volatile uintptr_t active_pgd_paddr;
	volatile uint32_t address_space_state;
	struct thread *sched_next_thread;
	struct thread *current_thread;
	struct address_space *sched_next_address_space;
	struct address_space *active_address_space;
	struct address_space *sched_prev_address_space;
	volatile uint64_t switch_generation;
	struct thread *sched_prev_thread;
	struct address_space *user_return_address_space;
	uintptr_t user_fs_base;

	uint32_t apic_id;
	uint32_t acpi_id;

	uint64_t gdt[6];
	tss_t tss;

	uint64_t flags;
	guarded_stack_mapping_t ist_stack[3];

	struct intr_regs_frame *sched_idle_frame;
	volatile uint32_t tlb_request_busy;
	volatile uintptr_t tlb_request_pgd_paddr;
	volatile uintptr_t tlb_request_vaddr;
	volatile uint32_t exception_active;
	volatile uint32_t sched_transition_stage;
	volatile uint64_t tlb_request_generation;
	volatile uint64_t tlb_ack_generation;
	uint8_t lockdep_depth;
	struct {
		const void *lock;
		uint16_t rank;
		const char *name;
	} lockdep_held[LOCKDEP_MAX_HELD];
	struct intr_regs_frame sched_idle_context;
	uint8_t sched_idle_fx_state[FXSAVE_AREA_SIZE]
		__attribute__((aligned(FXSAVE_AREA_ALIGNMENT)));
	uint32_t interrupt_dispatch_vector;
	uint32_t interrupt_dispatch_depth;
	guarded_stack_mapping_t bootstrap_stack;
	volatile uintptr_t user_copy_source_begin;
	volatile uintptr_t user_copy_source_end;
	volatile uint32_t user_copy_state;
	volatile uint32_t fatal_stop_targeted;
	volatile uint32_t fatal_stop_acknowledged;
	volatile uint32_t fatal_ist_active;
	x86_crash_slot_t crash_slot;
} cpu_t;

typedef struct {
	uint32_t state;
	struct address_space *active_address_space;
	uintptr_t active_pgd_paddr;
	uint64_t switch_generation;
} cpu_address_space_snapshot_t;

static inline cpu_address_space_snapshot_t cpu_address_space_snapshot_load(
		const cpu_t *cpu) {
	while(1) {
		uint64_t generation_before = atomic_load(&cpu->switch_generation,
			ATOMIC_ACQUIRE);
		if(generation_before & 1) continue;
		uint32_t state_before = atomic_load(&cpu->address_space_state,
			ATOMIC_ACQUIRE);
		struct address_space *active = atomic_load(
			&cpu->active_address_space, ATOMIC_ACQUIRE);
		uintptr_t active_pgd = atomic_load(&cpu->active_pgd_paddr,
			ATOMIC_ACQUIRE);
		uint32_t state_after = atomic_load(&cpu->address_space_state,
			ATOMIC_ACQUIRE);
		uint64_t generation_after = atomic_load(&cpu->switch_generation,
			ATOMIC_ACQUIRE);
		if(state_before != state_after
				|| generation_before != generation_after
				|| (generation_after & 1))
			continue;
		return (cpu_address_space_snapshot_t) {
			.state = state_after,
			.active_address_space = active,
			.active_pgd_paddr = active_pgd,
			.switch_generation = generation_after,
		};
	}
}

static inline bool cpu_address_space_snapshot_valid(
		const cpu_address_space_snapshot_t *snapshot) {
	if(snapshot->state == CPU_AS_SWITCHING) return true;
	if(snapshot->state == CPU_AS_KERNEL)
		return snapshot->active_address_space == NULL;
	return snapshot->state == CPU_AS_USER
		&& snapshot->active_address_space != NULL;
}

static inline bool cpu_address_space_state_valid(const cpu_t *cpu) {
	cpu_address_space_snapshot_t snapshot =
		cpu_address_space_snapshot_load(cpu);
	return cpu_address_space_snapshot_valid(&snapshot);
}

static_assert(sizeof(cpu_t) <= PERCPU_MAX_SIZE);
static_assert(offsetof(cpu_t, active_pgd_paddr) == CPU_ACTIVE_PGD_OFFSET);
static_assert(offsetof(cpu_t, address_space_state)
	== CPU_ADDRESS_SPACE_STATE_OFFSET);
static_assert(offsetof(cpu_t, sched_next_thread) == CPU_SCHED_NEXT_THREAD_OFFSET);
static_assert(offsetof(cpu_t, current_thread) == CPU_CURRENT_THREAD_OFFSET);
static_assert(offsetof(cpu_t, sched_next_address_space)
	== CPU_SCHED_NEXT_ADDRESS_SPACE_OFFSET);
static_assert(offsetof(cpu_t, active_address_space)
	== CPU_ACTIVE_ADDRESS_SPACE_OFFSET);
static_assert(offsetof(cpu_t, sched_prev_address_space)
	== CPU_SCHED_PREV_ADDRESS_SPACE_OFFSET);
static_assert(offsetof(cpu_t, switch_generation)
	== CPU_SWITCH_GENERATION_OFFSET);
static_assert(offsetof(cpu_t, sched_prev_thread)
	== CPU_SCHED_PREV_THREAD_OFFSET);
static_assert(offsetof(cpu_t, user_return_address_space)
	== CPU_USER_RETURN_ADDRESS_SPACE_OFFSET);
static_assert(offsetof(cpu_t, user_fs_base) == CPU_USER_FS_BASE_OFFSET);
static_assert(offsetof(cpu_t, sched_transition_stage)
	== CPU_SCHED_TRANSITION_STAGE_OFFSET);
static_assert(offsetof(cpu_t, fatal_ist_active)
	== CPU_FATAL_IST_ACTIVE_OFFSET);

#define per_cpu                                                                \
	({                                                                           \
		cpu_t volatile *__processor;                                               \
		__asm__ volatile("movq %%gs:%c1, %0"                                       \
										 : "=r"(__processor)                                       \
										 : "i"(offsetof(cpu_t, self)));                            \
		__processor;                                                               \
	})

void cpu_register(uint32_t apic_id, uint32_t acpi_id, uint64_t flags);
cpu_t *cpu_get_by_apic_id(uint32_t apic_id);
cpu_t *cpu_diagnostic_self(void);
void cpu_validate_required_features(void);
void cpu_init_self(void);
void cpu_mark_diagnostic_ready(void);
void cpu_wakeup_all_ap(void);
extern list_node_t cpu_list;

/*
 * AP 启动覆盖：只对“我们尝试启动的那批 CPU”有确定答案，不声称硬件全集。
 * 未知的来源是启动循环没跑完，或还有 CPU 既没 READY 也没被显式记为不可用。
 */
typedef struct {
	uint32_t started;
	uint32_t skipped_unusable;
	uint32_t pending;
	bool attempts_complete;
} cpu_start_coverage_t;

cpu_start_coverage_t cpu_start_coverage_snapshot(void);

static inline bool cpu_start_coverage_known(const cpu_start_coverage_t *coverage) {
	return coverage && coverage->attempts_complete && coverage->pending == 0;
}

#endif
