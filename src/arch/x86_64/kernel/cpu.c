#include <kernel/cpu.h>
#include <boot/environment.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/paging.h>
#include <kernel/apic.h>
#include <kernel/io.h>
#include <kernel/intr.h>
#include <kernel/clocksource.h>
#include <kernel/cache.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif
#include <kernel/sched.h>

#include <mm/vmem.h>
#include <mm/buddy.h>

#include <utils/memutils.h>
#include <kernel/panic.h>
#include <utils/atomic.h>

// 与src/arch/x86_64/bin/ap_boot.nasm同步
#define AP_STARTUP_TIMEOUT TIME_1S
/* Every field already has the NASM-required natural offset.  Do not mark this
 * structure packed: is_ready is shared atomically between BSP and AP and its
 * type must retain at least uint32_t alignment for every supported compiler. */
typedef struct {
	uint64_t cr3;
	uintptr_t stack_top;
	void *ap_main;
	uint32_t is_ready;
} ap_bootstrap_data_t;
static_assert(offsetof(ap_bootstrap_data_t, cr3) == 0,
	"ap_boot.nasm CR3 offset mismatch");
static_assert(offsetof(ap_bootstrap_data_t, stack_top) == 8,
	"ap_boot.nasm stack offset mismatch");
static_assert(offsetof(ap_bootstrap_data_t, ap_main) == 16,
	"ap_boot.nasm entry offset mismatch");
static_assert(offsetof(ap_bootstrap_data_t, is_ready) == 24,
	"AP readiness offset mismatch");
static_assert(0x7600 + sizeof(ap_bootstrap_data_t)
	<= AP_BOOTSTRAP_PADDR + 2 * MEM_4K,
	"AP parameters exceed reserved bootstrap pages");
#define AP_PARAM                                                               \
	((ap_bootstrap_data_t volatile *)vmem_higher_half(0x7600))

incbin_extern(ap_boot);

typedef struct __packed {
	uint16_t limit0;
	uint16_t base0;
	uint8_t base1;
	unsigned type : 4;
	unsigned system : 1;
	unsigned dpl : 2;
	bool present : 1;
	unsigned limit1 : 4;
	unsigned reserved0 : 4;
	uint8_t base2;
	uint32_t base3;
	uint32_t reserved1;
} tss_entry_t;

GLOBAL_LIST_HEAD list_node_t cpu_list = {0};

void cpu_validate_required_features(void) {
	uint32_t eax, ebx, ecx, edx;
	io_cpuid(CPUID_LEAF_FEATURES, &eax, &ebx, &ecx, &edx);
	(void)eax;
	(void)ebx;
	(void)ecx;
	if(!(edx & CPUID_FEATURE_TSC)) panic("cpu: TSC support is required");
	if(!(edx & CPUID_FEATURE_APIC)) panic("cpu: local APIC support is required");
	if(!(edx & CPUID_FEATURE_PAT)) panic("cpu: PAT support is required");
	if(!(edx & CPUID_FEATURE_FXSR))
		panic("cpu: FXSAVE/FXRSTOR support is required");
	if(!(edx & CPUID_FEATURE_SSE)) panic("cpu: SSE support is required");

	io_cpuid(CPUID_LEAF_EXTENDED_MAX, &eax, &ebx, &ecx, &edx);
	if(eax < CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES)
		panic("cpu: extended CPUID leaves are required");
	io_cpuid(CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES, &eax, &ebx, &ecx, &edx);
	if(!(edx & CPUID_EXTENDED_PROCESSOR_FEATURE_NX))
		panic("cpu: NX support is required");
}

void cpu_register(uint32_t apic_id, uint32_t acpi_id, uint64_t flags) {
	cpu_t *existing = NULL;
	list_for_each_entry(existing, &cpu_list, node) {
		if(existing->apic_id == apic_id || existing->acpi_id == acpi_id)
			panic("cpu: duplicate MADT processor apic=%u acpi=%u",
				apic_id, acpi_id);
	}

	page_t *page = buddy_alloc(ZONE_NORMAL, 0);
	if(!page) panic("cpu: failed to allocate memory for percpu area");

	cpu_t *cpu = (cpu_t *)vmem_higher_half_from_page(page);
	memset(cpu, 0, sizeof(cpu_t));

	cpu->self = cpu;
	cpu->apic_id = apic_id;
	cpu->acpi_id = acpi_id;
	cpu->flags = flags;

	list_append(&cpu_list, &cpu->node);
}

cpu_t *cpu_get_by_apic_id(uint32_t apic_id) {
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if(cpu->apic_id == apic_id) return cpu;
	}

	return NULL;
}

cpu_t *cpu_diagnostic_self(void) {
	uintptr_t gs_base = io_rdmsr(MSR_GS_BASE);
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if((uintptr_t)cpu != gs_base) continue;
		return (atomic_load(&cpu->flags, ATOMIC_ACQUIRE) & CPU_DIAG_READY)
			? cpu : NULL;
	}
	return NULL;
}

void cpu_init_self() {
	cpu_validate_required_features();
	x86_cache_validate_cpu();
	cpu_t *cpu = cpu_get_by_apic_id(apic_get_self_id());
	if(!cpu) panic("cpu: failed to get cpu for self");

	// 初始化SSE
	uint64_t cr0, cr4;

	__asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
	cr0 &= ~(CR0_EMULATE_COPROCESSOR | CR0_TASK_SWITCHED);
	cr0 |= CR0_MONITOR_COPROCESSOR | CR0_NUMERIC_ERROR | CR0_WRITE_PROTECT;
	__asm__ volatile("mov %0, %%cr0" : : "r"(cr0));

	__asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
	cr4 |= CR4_OS_FXSAVE | CR4_OS_UNMASKED_SIMD_EXCEPTIONS;
	__asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
	io_wrmsr(MSR_EFER, io_rdmsr(MSR_EFER) | EFER_NXE);

	// 初始化GDT
	cpu->gdt[0] = 0;
	cpu->gdt[GDT_KERNEL_CS_IDX] = MAKE_GDT_CS64_ENTRY(0);
	cpu->gdt[GDT_USER_CS_IDX] = MAKE_GDT_CS64_ENTRY(3);
	cpu->gdt[GDT_USER_DS_IDX] = MAKE_GDT_DS64_ENTRY(3);
	cpu->gdt[GDT_TSS_IDX] = 0;
	cpu->gdt[GDT_TSS_IDX + 1] = 0;

	//	初始化TSS
	uintptr_t current_rsp;
	__asm__ volatile("mov %%rsp, %0" : "=r"(current_rsp));
	cpu->tss.rsp[0] = current_rsp;
	cpu->tss.iopb = sizeof(cpu->tss);
	tss_entry_t *tss_entry = (tss_entry_t *)&cpu->gdt[GDT_TSS_IDX];
	uint32_t tss_limit = sizeof(tss_t) - 1;
	uintptr_t tss_base = (uintptr_t)&cpu->tss;

	tss_entry->present = true;
	tss_entry->system = 0;
	tss_entry->dpl = PRIVILEGE_LEVEL_KERNEL;
	tss_entry->type = GDT_SYSTEM_TYPE_TSS_AVAILABLE;
	tss_entry->limit0 = (tss_limit & 0xffff);
	tss_entry->limit1 = (tss_limit >> 16) & 0b1111;
	tss_entry->base0 = (tss_base & 0xffff);
	tss_entry->base1 = (tss_base >> 16) & 0xff;
	tss_entry->base2 = (tss_base >> 24) & 0xff;
	tss_entry->base3 = (tss_base >> 32);

	struct __packed {
		uint16_t limit;
		uintptr_t base;
	} gdtr = {
			.limit = sizeof(cpu->gdt) - 1,
			.base = (uintptr_t)cpu->gdt,
	};

	__asm__ volatile("cli;"
									 "lgdt %0;"
									 "pushq $1 << 3;"
									 "leaq 3(%%rip), %%rax;"
									 "pushq %%rax;"
									 "lretq;"
									 "mov $0, %%rax;"
									 "mov %%rax, %%ds;"
									 "mov %%rax, %%es;"
									 "mov %%rax, %%fs;"
									 "mov %%rax, %%gs;"
									 "mov %%rax, %%ss;"
									 "mov $4 << 3, %%eax;"
									 "ltr %%ax" ::"m"(gdtr) : "rax", "memory");

	/* User GS is intentionally unsupported; fatal IST uses zero to detect the
	 * return-side swapgs window before entering any GS-dependent C code. */
	io_wrmsr(MSR_GS_BASE, 0);
	io_wrmsr(MSR_KERN_GS_BASE, (uintptr_t)cpu);
	asm volatile("swapgs");
	for(size_t i = 0; i < 3; i++) {
		if(paging_ist_stack_alloc(&cpu->ist_stack[i]) != 0)
			panic("cpu: failed to allocate guarded IST stack");
		cpu->tss.ist[i] = cpu->ist_stack[i].usable_top;
	}
	atomic_store(&cpu->active_pgd_paddr,
		g_kernel_pgd_paddr, ATOMIC_RELEASE);
	atomic_store(&cpu->address_space_state, CPU_AS_KERNEL, ATOMIC_RELEASE);
	cpu->active_address_space = NULL;

	debug_msg("cpu: core 0x%x up\n", apic_get_self_id());
}

void cpu_mark_diagnostic_ready(void) {
	for(size_t i = 0; i < 3; ++i)
		if(per_cpu->tss.ist[i] == 0)
			panic("cpu: diagnostic readiness without IST stack");
	atomic_fetch_or(&per_cpu->flags, CPU_DIAG_READY, ATOMIC_RELEASE);
}

void cpu_ap_startup_routine() {
	cpu_validate_required_features();
	apic_ap_init();
	cpu_init_self();
	intr_load_idt();
	cpu_mark_diagnostic_ready();
	sched_init_cpu();

	atomic_store(&AP_PARAM->is_ready, 1, ATOMIC_RELEASE);

	apic_start_timer();

	while(1) {
		kernel_reap_deferred(16);
		asm volatile("hlt");
	}
}

void apic_check_esr() {
	uint32_t esr = apic_read32(APIC_REG_ESR);
	if(esr) printk("cpu: apic error: %x\n", esr);
}

static void cpu_wakeup_ap(cpu_t *cpu) {
	if(paging_thread_kernel_stack_alloc(&cpu->bootstrap_stack) != 0)
		panic("cpu: failed to allocate guarded AP bootstrap stack");

	debug_msg("cpu_wakeup_ap: waking up core %d\n", cpu->apic_id);

	AP_PARAM->stack_top = cpu->bootstrap_stack.usable_top;

	atomic_store(&AP_PARAM->is_ready, 0, ATOMIC_RELAXED);
	mb();

	apic_check_esr();
	apic_ipi_send(cpu->apic_id, IPI_INIT | IPI_ASSERT | IPI_LEVEL_TRIGGER, 0);
	clocksource_busywait(10 * TIME_1MS);

	apic_check_esr();
	apic_ipi_send(cpu->apic_id, IPI_INIT | IPI_LEVEL_TRIGGER, 0);

	clocksource_busywait(1 * TIME_1MS);

	for(uint64_t i = 0; i < 2; ++i) {
		apic_check_esr();
		apic_ipi_send(cpu->apic_id, IPI_STARTUP,
									(uint8_t)(AP_BOOTSTRAP_PADDR >> MEM_4KSHIFT));
		clocksource_busywait(200 * TIME_1US);
	}

	apic_check_esr();

	uint64_t deadline = clocksource_ns() + AP_STARTUP_TIMEOUT;
	while(!atomic_load(&AP_PARAM->is_ready, ATOMIC_ACQUIRE)
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(!atomic_load(&AP_PARAM->is_ready, ATOMIC_ACQUIRE))
		panic("cpu: AP startup timed out: apic_id=%u", cpu->apic_id);

}

#ifdef QEMU_INTEGRATION_TEST
static uint32_t cpu_test_started_aps;

static bool cpu_test_ap_partial_start_enabled(void) {
	return integration_test_injection_enabled(
		INTEGRATION_TEST_INJECTION_AP_PARTIAL_START_FATAL);
}

static void cpu_test_before_ap_start(const cpu_t *cpu) {
	if(cpu_test_started_aps != 1) return;
	printk("test: triggering partial AP startup fatal-stop probe "
		"started_aps=%u next_apic=%u\n", cpu_test_started_aps, cpu->apic_id);
	panic("test: injected partial AP startup failure after one AP "
		"started next_apic=%u", cpu->apic_id);
}

static void cpu_test_after_ap_start(void) {
	cpu_test_started_aps++;
}
#endif

/*
 * AP 启动是串行同步的：cpu_wakeup_ap() 等到 is_ready，超时就 panic，所以循环正常
 * 跑完即意味着每个被尝试的 CPU 都到了 READY。这里只记“循环跑完了”这一个事实；
 * 覆盖的强度（只对已尝试集合负责，不声称硬件全集）见 cpu.h。
 */
static bool ap_start_attempts_complete;

cpu_start_coverage_t cpu_start_coverage_snapshot(void) {
	cpu_start_coverage_t coverage = {
		.attempts_complete = ap_start_attempts_complete,
	};
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if(cpu->flags & CPU_BSP) continue;
		uint64_t flags = atomic_load(&cpu->flags, ATOMIC_ACQUIRE);
		if(flags & CPU_DIAG_READY) coverage.started++;
		else if((flags & CPU_USABLE_FLAGS) == 0) coverage.skipped_unusable++;
		else coverage.pending++;
	}
	return coverage;
}

void cpu_wakeup_all_ap() {
	if(g_kernel_pgd_paddr > UINT32_MAX)
		panic("cpu: AP bootstrap CR3 is above 4 GiB: 0x%lx",
			g_kernel_pgd_paddr);
	if(incbin_sizeof(ap_boot) > MEM_4K)
		panic("cpu: AP bootstrap image exceeds one executable page: %zu",
			incbin_sizeof(ap_boot));
	memset((void *)AP_PARAM, 0, sizeof(ap_bootstrap_data_t));
	memcpy((void *)vmem_higher_half(AP_BOOTSTRAP_PADDR), &__ap_boot,
				 incbin_sizeof(ap_boot));
	paging_ap_bootstrap_prepare_rwx();

	AP_PARAM->cr3 = g_kernel_pgd_paddr;
	AP_PARAM->ap_main = (void *)cpu_ap_startup_routine;

	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if((cpu->flags & CPU_BSP) == 0) {
			if((cpu->flags & CPU_USABLE_FLAGS) == 0) {
				debug_msg("cpu: skipping unusable core@%016lx=> apic_id=%u, flags=%lx\n",
									(uintptr_t)cpu, cpu->apic_id, cpu->flags);
				continue;
			}

#ifdef QEMU_INTEGRATION_TEST
			if(cpu_test_ap_partial_start_enabled())
				cpu_test_before_ap_start(cpu);
#endif
			cpu_wakeup_ap(cpu);
#ifdef QEMU_INTEGRATION_TEST
			if(cpu_test_ap_partial_start_enabled())
				cpu_test_after_ap_start();
#endif
		}
	}
	ap_start_attempts_complete = true;
	paging_ap_bootstrap_finalize_rx();
	const boot_resource_record_t *trampoline =
		boot_env_resource_find_kind(BOOT_RESOURCE_AP_TRAMPOLINE);
	const boot_resource_record_t *parameter =
		boot_env_resource_find_kind(BOOT_RESOURCE_AP_PARAMETER);
	if(!trampoline || !parameter
			|| boot_resource_promote_never_reclaim(trampoline->resource_id,
				BOOT_RESOURCE_RELEASE_AP_STARTUP) != 0
			|| boot_resource_promote_never_reclaim(parameter->resource_id,
				BOOT_RESOURCE_RELEASE_AP_STARTUP) != 0)
		panic("cpu: failed to retain AP bootstrap resources");
}
