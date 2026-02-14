#include <kernel/cpu.h>

#include <mm/vmem.h>
#include <mm/buddy.h>

#include <kernel/paging.h>
#include <kernel/apic.h>
#include <kernel/io.h>
#include <kernel/intr.h>

#include <acpi/hpet.h>

#include <utils/memutils.h>
#include <utils/debug.h>

// 与src/arch/x86_64/bin/ap_boot.nasm同步
#define AP_STARTUP_ADDR 0x6000
// #define AP_PARAM_CR3 0x7600
// #define AP_PARAM_RSP 0x7608
// #define AP_PARAM_JUMPADDR 0x7610
typedef struct __packed {
	uint64_t cr3;
	uintptr_t stack_bottom;
	void *ap_main;
	uint32_t is_ready;
} ap_bootstrap_data_t;
#define AP_PARAM                                                               \
	((ap_bootstrap_data_t volatile *)(VADDR_HIGHER_HALF_MASK | 0x7600))

incbin_extern(ap_boot);

typedef struct __packed {
	uint16_t limit0;
	uint16_t base0;
	uint8_t base1;
	unsigned flag : 4;
	unsigned desc_type : 1;
	unsigned privilege : 2;
	bool is_vaild : 1;
	unsigned limit1 : 4;
	unsigned usused : 4;
	uint8_t base2;
	uint32_t base3;
	uint32_t reserved;
} tss_entry_t;

GLOBAL_LIST_HEAD static list_node_t cpu_list = {0};

void cpu_register(uint32_t apic_id, uint32_t acpi_id, uint64_t flags) {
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

void cpu_init_self() {
	cpu_t *cpu = cpu_get_by_apic_id(apic_get_self_id());
	if(!cpu) panic("cpu: failed to get cpu for self");

	// 初始化SSE
	uint64_t cr0, cr4;

	__asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
	cr0 &= ~BIT(2);
	cr0 |= BIT(1);
	__asm__ volatile("mov %0, %%cr0" : : "r"(cr0));

	__asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
	cr4 |= BIT(9) | BIT(10);
	__asm__ volatile("mov %0, %%cr4" : : "r"(cr4));

	// 初始化GDT
	cpu->gdt[0] = 0;
	cpu->gdt[GDT_KERNEL_CS_IDX] = MAKE_GDT_CS64_ENTRY(0);
	cpu->gdt[GDT_USER_CS_IDX] = MAKE_GDT_CS64_ENTRY(3);
	cpu->gdt[GDT_USER_DS_IDX] = MAKE_GDT_DS64_ENTRY(3);
	cpu->gdt[GDT_TSS_IDX] = 0;
	cpu->gdt[GDT_TSS_IDX + 1] = 0;

	//	初始化TSS
	tss_entry_t *tss_entry = (tss_entry_t *)&cpu->gdt[GDT_TSS_IDX];
	uint32_t tss_limit = sizeof(tss_t) - 1;
	uintptr_t tss_base = (uintptr_t)&cpu->tss;

	tss_entry->is_vaild = 1;
	tss_entry->desc_type = 0;
	tss_entry->privilege = 0;
	tss_entry->flag = 0x9;
	tss_entry->limit0 = (tss_limit & 0xffff);
	tss_entry->limit1 = (tss_limit >> 16) & 0b1111;
	tss_entry->base0 = (tss_base & 0xffff);
	tss_entry->base1 = (tss_base >> 16) & 0xff;
	tss_entry->base2 = (tss_base >> 24) & 0xff;
	tss_entry->base3 = (tss_base >> 32);

	struct __packed {
		uint16_t limit;
		uint64_t base;
	} gdtr = {
			.limit = sizeof(cpu->gdt) - 1,
			.base = (uint64_t)cpu->gdt,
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
									 "mov $4 << 3, %%rax;"
									 "ltr %%rax" ::"m"(gdtr));

	io_wrmsr(MSR_KERN_GS_BASE, (uintptr_t)cpu);
	asm volatile("swapgs");

	debug_msg("cpu: core 0x%x up", apic_get_self_id());
}

void cpu_ap_startup_routine() {
	apic_ap_init();
	cpu_init_self();
	intr_load_idt();

	AP_PARAM->is_ready = 1;

	while(1) {
		serial_printf("我是%u号核心!\n", per_cpu->apic_id);
		hpet_sleep(1000000000);
	}
}

void apic_check_esr() {
	uint32_t esr = apic_read32(APIC_REG_ESR);
	if(esr) serial_printf("cpu: apic error: %x\n", esr);
}

static void cpu_wakeup_ap(cpu_t *cpu) {
	page_t *stack = buddy_alloc(ZONE_NORMAL, CPU_STACK_ORDER);
	if(!stack) panic("cpu: failed to allocate memory for ap stack");

	debug_msg("cpu_wakeup_ap: waking up core %d", cpu->apic_id);

	AP_PARAM->stack_bottom = (uintptr_t)vmem_higher_half_from_page(stack);

	AP_PARAM->is_ready = 0;

	apic_check_esr();
	apic_send_ipi(cpu->apic_id, IPI_INIT | IPI_ASSERT | IPI_LEVEL_TRIGGER, 0);
	hpet_sleep(10 * NS_PER_MSEC);

	apic_check_esr();
	apic_send_ipi(cpu->apic_id, IPI_INIT | IPI_LEVEL_TRIGGER, 0);

	hpet_sleep(1 * NS_PER_MSEC);

	for(uint64_t i = 0; i < 2; ++i) {
		apic_check_esr();
		apic_send_ipi(cpu->apic_id, IPI_STARTUP,
									(uint8_t)(AP_STARTUP_ADDR >> MEM_4KSHIFT));
		hpet_sleep(200 * NS_PER_USEC);
	}

	apic_check_esr();

	hpet_sleep(1000000);

	while(!AP_PARAM->is_ready);

	cpu->flags |= CPU_ENABLED;
}

void cpu_wakeup_all_ap() {
	memset((void *)AP_PARAM, 0, sizeof(ap_bootstrap_data_t));
	memcpy((void *)vmem_higher_half(AP_STARTUP_ADDR), &__ap_boot,
				 incbin_sizeof(ap_boot));

	AP_PARAM->cr3 = (uintptr_t)paging_get_kpgd() & ~VADDR_HIGHER_HALF_MASK;
	AP_PARAM->ap_main = (void *)cpu_ap_startup_routine;

	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if((cpu->flags & CPU_BSP) == 0) {
			if((cpu->flags & 0b11) == 0) {
				debug_msg("cpu: skipping unusable core@%016lx=> apic_id=%u, flags=%lx",
									(uintptr_t)cpu, cpu->apic_id, cpu->flags);
				continue;
			}

			cpu_wakeup_ap(cpu);
		}
	}
}