#include <kernel/apic.h>
#include <kernel/io.h>
#include <kernel/cpu.h>
#include <kernel/clocksource.h>
#include <kernel/log.h>
#include <kernel/paging.h>

#include <acpi/table.h>

#include <mm/vmem.h>

#include <utils/memutils.h>
#include <kernel/panic.h>

#define LEGACY_PIC_MASTER_DATA_PORT 0x21
#define LEGACY_PIC_SLAVE_DATA_PORT 0xa1
#define LEGACY_PIC_MASK_ALL 0xff
#define APIC_IPI_SEND_TIMEOUT TIME_1S
#define APIC_FATAL_ACK_SPIN_LIMIT 10000000U

static uintptr_t mmio_base = 0;
static uint64_t apic_physical_base;
static volatile uint32_t nmi_stop_available;
static volatile uint32_t fatal_stop_state;
static volatile uint32_t fatal_stop_acks;
static volatile uintptr_t fatal_stop_owner;

enum {
	APIC_FATAL_STOP_IDLE,
	APIC_FATAL_STOP_PREPARING,
	APIC_FATAL_STOP_STOPPING,
	APIC_FATAL_STOP_TERMINAL,
};

static bool apic_cpu_has_x2apic(void) {
	uint32_t eax, ebx, ecx, edx;
	io_cpuid(CPUID_LEAF_FEATURES, &eax, &ebx, &ecx, &edx);
	return (ecx & CPUID_FEATURE_X2APIC) != 0;
}

static void apic_enable_local(bool use_x2apic) {
	uint64_t apic_msr = io_rdmsr(MSR_APIC_BASE);
	if(use_x2apic) {
		if(!apic_cpu_has_x2apic())
			panic("apic: BSP-selected x2APIC is unavailable on this CPU");
		/* Disabled -> x2APIC is not a legal architectural transition. */
		if(!(apic_msr & MSR_APIC_BASE_ENABLE_APIC)) {
			apic_msr &= ~MSR_APIC_BASE_ENABLE_X2APIC;
			io_wrmsr(MSR_APIC_BASE,
				apic_msr | MSR_APIC_BASE_ENABLE_APIC);
			apic_msr = io_rdmsr(MSR_APIC_BASE);
		}
		io_wrmsr(MSR_APIC_BASE, apic_msr | MSR_APIC_BASE_ENABLE_APIC
			| MSR_APIC_BASE_ENABLE_X2APIC);
	} else {
		if(apic_physical_base & ~MSR_APIC_BASE_ADDRESS_MASK)
			panic("apic: xAPIC base is not representable: 0x%lx",
				apic_physical_base);
		/* x2APIC -> disabled -> xAPIC is the only legal downgrade. */
		if(apic_msr & MSR_APIC_BASE_ENABLE_X2APIC) {
			io_wrmsr(MSR_APIC_BASE, apic_msr
				& ~(MSR_APIC_BASE_ENABLE_APIC | MSR_APIC_BASE_ENABLE_X2APIC));
			apic_msr = io_rdmsr(MSR_APIC_BASE);
		}
		apic_msr &= ~(MSR_APIC_BASE_ADDRESS_MASK
			| MSR_APIC_BASE_ENABLE_X2APIC);
		apic_msr |= apic_physical_base | MSR_APIC_BASE_ENABLE_APIC;
		io_wrmsr(MSR_APIC_BASE, apic_msr);
	}

	apic_msr = io_rdmsr(MSR_APIC_BASE);
	if(!(apic_msr & MSR_APIC_BASE_ENABLE_APIC)
			|| ((apic_msr & MSR_APIC_BASE_ENABLE_X2APIC) != 0) != use_x2apic)
		panic("apic: failed to enter selected local APIC mode");
}

struct apic_madt_context {
	uint64_t physical_base;
	bool address_overridden;
};

static int apic_madt_entry(const struct acpi_entry_hdr *entry, void *context) {
	struct apic_madt_context *ctx = context;
	switch(entry->type) {
	case ACPI_MADT_ENTRY_TYPE_LAPIC: {
		if(entry->length < sizeof(struct acpi_madt_lapic)) return -EINVAL;
		const struct acpi_madt_lapic *lapic =
			(const struct acpi_madt_lapic *)entry;
		debug_msg("apic: madt_lapic: new processor 0x%x\n", lapic->uid);
		cpu_register(lapic->id, lapic->uid, lapic->flags);
		break;
	}
	case ACPI_MADT_ENTRY_TYPE_LOCAL_X2APIC: {
		if(entry->length < sizeof(struct acpi_madt_x2apic)) return -EINVAL;
		const struct acpi_madt_x2apic *lx2apic =
			(const struct acpi_madt_x2apic *)entry;
		debug_msg("apic: madt_x2apic: new processor 0x%x\n", lx2apic->uid);
		cpu_register(lx2apic->id, lx2apic->uid, lx2apic->flags);
		break;
	}
	case ACPI_MADT_ENTRY_TYPE_LAPIC_ADDRESS_OVERRIDE: {
		if(entry->length < sizeof(struct acpi_madt_lapic_address_override)
				|| ctx->address_overridden)
			return -EINVAL;
		const struct acpi_madt_lapic_address_override *override =
			(const struct acpi_madt_lapic_address_override *)entry;
		ctx->physical_base = override->address;
		ctx->address_overridden = true;
		break;
	}
	default:
		break;
	}
	return 0;
}

void apic_init() {
	const void *table;
	size_t table_length;
	if(acpi_table_find("APIC", &table, &table_length) != 0)
		panic("apic: can't get MADT table from acpi");

	const struct acpi_madt *madt = table;
	struct apic_madt_context context = {
		.physical_base = madt->local_interrupt_controller_address,
	};
	if(table_length < sizeof(*madt)
			|| acpi_madt_for_each(madt, apic_madt_entry, &context) != 0)
		panic("apic: malformed MADT");

	apic_physical_base = context.physical_base;
	bool use_x2apic = apic_cpu_has_x2apic();
	if(use_x2apic) {
		mmio_base = 0;
	} else {
		cpu_t *cpu = NULL;
		list_for_each_entry(cpu, &cpu_list, node) {
			if(cpu->apic_id > UINT8_MAX)
				panic("apic: xAPIC cannot address CPU APIC ID %u",
					cpu->apic_id);
		}
		if(!paging_physical_range_in_direct_map_window(
				context.physical_base, MEM_4K))
			panic("apic: LAPIC physical window 0x%lx is outside direct map",
				context.physical_base);
		if(paging_direct_map_set_uc((uintptr_t)context.physical_base,
				MEM_4K, &mmio_base) != 0)
			panic("apic: failed to map LAPIC MMIO window");
	}

	//	禁用传统PIC
	io_write8(LEGACY_PIC_MASTER_DATA_PORT, LEGACY_PIC_MASK_ALL);
	io_write8(LEGACY_PIC_SLAVE_DATA_PORT, LEGACY_PIC_MASK_ALL);

	apic_enable_local(use_x2apic);
	uint64_t apic_msr = io_rdmsr(MSR_APIC_BASE);

	if((apic_msr & MSR_APIC_BASE_ENABLE_X2APIC) != 0) {
		debug_msg("apic: using x2APIC\n");
		mmio_base = 0;
	} else {
		debug_msg("apic: using xAPIC\n");
	}

	for(uint64_t i = 0; i < 6; ++i) apic_write_lvt(i, APIC_LVT_MASKED);
	/*
	 * QEMU inject-nmi (QMP and HMP) delivers via the LINT1 LVT entry when
	 * the local APIC is enabled.  The guest keeps LINT1 programmed for NMI
	 * delivery so a host-injected diagnostic NMI reaches the vector-2 IST
	 * handler; the handler classifies it as architectural NMI with
	 * origin=unknown rather than assuming a specific host source.
	 */
	apic_write_lvt(LVT_IDX_LINT1, APIC_LVT_DELIVERY_NMI);
	apic_write32(APIC_REG_SVR, APIC_SVR_ENABLED);
}

uint32_t apic_ap_init() {
	apic_enable_local(mmio_base == 0);

	for(uint64_t i = 0; i < 6; ++i) apic_write_lvt(i, APIC_LVT_MASKED);
	apic_write_lvt(LVT_IDX_LINT1, APIC_LVT_DELIVERY_NMI);

	apic_write32(APIC_REG_SVR, APIC_SVR_ENABLED);

	return apic_get_self_id();
}

void apic_write32(uint32_t reg, uint32_t val) {
	if(mmio_base) {
		mmio_write32(mmio_base, reg, val);
	} else {
		io_wrmsr(0x800 + (reg >> 4), val);
	}
}

void apic_write64(uint32_t reg, uint64_t val) {
	if(mmio_base) {
		mmio_write32(mmio_base, reg + 0x10, val >> 32);
		mmio_write32(mmio_base, reg, val);
	} else {
		io_wrmsr(0x800 + (reg >> 4), val);
	}
}

uint32_t apic_read32(uint32_t reg) {
	if(mmio_base) {
		return mmio_read32(mmio_base, reg);
	} else {
		return io_rdmsr(0x800 + (reg >> 4));
	}
}

static bool apic_vector_bit(uint32_t base, uint8_t vector) {
	uint32_t reg = base + ((uint32_t)(vector >> 5) << 4);
	uint32_t bit = UINT32_C(1) << (vector & 31U);
	return (apic_read32(reg) & bit) != 0;
}

bool apic_vector_pending(uint8_t vector) {
	return apic_vector_bit(APIC_REG_IRR_BASE, vector);
}

bool apic_vector_in_service(uint8_t vector) {
	return apic_vector_bit(APIC_REG_ISR_BASE, vector);
}

bool apic_vector_quiescent(uint8_t vector) {
	return !apic_vector_pending(vector) && !apic_vector_in_service(vector);
}





void apic_write_lvt(uint32_t index, uint32_t val) {
	apic_write32(APIC_REG_LVT_BASE + (index << 4), val);
}



static void xapic_wait_icr_idle(uint32_t target, uint32_t ipi_type,
		uint8_t vector) {
	uint64_t start = clocksource_ns();
	while(apic_read32(APIC_REG_ICR) & APIC_ICR_SEND_PENDING) {
		if(clocksource_ns() - start >= APIC_IPI_SEND_TIMEOUT)
			panic("apic: IPI send timed out target=%u type=%x vector=%u",
				target, ipi_type, vector);
		asm volatile("pause");
	}
}

static void apic_icr_send(uint32_t target, uint64_t value,
		uint32_t ipi_type, uint8_t vector) {
	if(!mmio_base) {
		apic_write64(APIC_REG_ICR, value);
		return;
	}
	uintptr_t irq_flags;
	asm volatile("pushfq; popq %0; cli" : "=r"(irq_flags) : : "memory");
	xapic_wait_icr_idle(target, ipi_type, vector);
	apic_write64(APIC_REG_ICR, value);
	xapic_wait_icr_idle(target, ipi_type, vector);
	asm volatile("pushq %0; popfq" : : "r"(irq_flags) : "memory");
}

void apic_ipi_send(uint32_t apic_id, uint32_t ipi_type, uint8_t vector) {
#ifdef ZERO_HOST_TEST
	/* Host不具备APIC寄存器；只省略最底层IPI写入，不替换调度事务。 */
	(void)apic_id; (void)ipi_type; (void)vector;
	return;
#endif
	uint32_t destination = mmio_base ? apic_id << 24 : apic_id;
	apic_icr_send(apic_id,
		((uint64_t)destination << 32) | (ipi_type << 8) | vector,
		ipi_type, vector);
}

void apic_ipi_broadcast_excluding_self(uint8_t vector) {
	apic_icr_send(UINT32_MAX,
		(IPI_FIXED << 8) | IPI_SHORTHAND_ALL_EXCLUDE_SELF | vector,
		IPI_FIXED, vector);
}

void apic_mark_nmi_stop_available(void) {
	atomic_store(&nmi_stop_available, 1, ATOMIC_RELEASE);
}

bool apic_fatal_stop_acknowledge(void) {
	if(atomic_load(&fatal_stop_state, ATOMIC_ACQUIRE)
			!= APIC_FATAL_STOP_STOPPING)
		return false;
	if(atomic_load(&per_cpu->fatal_stop_targeted, ATOMIC_ACQUIRE) == 0)
		return false;
	uint32_t expected = 0;
	if(atomic_compare_exchange_strong(&per_cpu->fatal_stop_acknowledged,
			&expected, 1, ATOMIC_ACQ_REL, ATOMIC_RELAXED))
		atomic_fetch_add(&fatal_stop_acks, 1, ATOMIC_RELEASE);
	return true;
}

bool apic_fatal_stop_owner_is_self(void) {
	return atomic_load(&fatal_stop_owner, ATOMIC_ACQUIRE)
		== (uintptr_t)per_cpu;
}

static void fatal_stop_join_as_target(void) {
	uint32_t spins = APIC_FATAL_ACK_SPIN_LIMIT;
	while(--spins != 0) {
		uint32_t state = atomic_load(&fatal_stop_state, ATOMIC_ACQUIRE);
		if(state == APIC_FATAL_STOP_TERMINAL) return;
		if(state == APIC_FATAL_STOP_STOPPING
				&& atomic_load(&per_cpu->fatal_stop_targeted, ATOMIC_ACQUIRE)) {
			(void)apic_fatal_stop_acknowledge();
			return;
		}
		asm volatile("pause");
	}
}

apic_fatal_stop_result_t apic_fatal_stop_others(void) {
	apic_fatal_stop_result_t result = {0};
	cpu_t *self = cpu_diagnostic_self();
	result.stop_available = self
		&& atomic_load(&nmi_stop_available, ATOMIC_ACQUIRE) != 0;
	uintptr_t owner = result.stop_available ? (uintptr_t)self : UINTPTR_MAX;
	uintptr_t expected_owner = 0;
	if(!atomic_compare_exchange_strong(&fatal_stop_owner, &expected_owner,
			owner, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
		if(self && expected_owner != UINTPTR_MAX) fatal_stop_join_as_target();
		return result;
	}
	atomic_store(&fatal_stop_state, APIC_FATAL_STOP_PREPARING, ATOMIC_RELEASE);
	result.owner = true;
	if(!result.stop_available) {
		atomic_store(&fatal_stop_state, APIC_FATAL_STOP_TERMINAL, ATOMIC_RELEASE);
		return result;
	}

	uint32_t self_apic_id = self->apic_id;
	uint32_t targets = 0;
	cpu_t *cpu = NULL;
	atomic_store(&fatal_stop_acks, 0, ATOMIC_RELAXED);
	atomic_store(&fatal_stop_state, APIC_FATAL_STOP_STOPPING, ATOMIC_RELEASE);

	/*
	 * Partial AP startup leaves MADT CPUs which do not yet have a valid IDT/IST.
	 * A shorthand broadcast would also hit those CPUs.  Send only to the
	 * CPU_DIAG_READY snapshot. Publish the complete target set before any ICR
	 * wait so a CPU concurrently losing fatal election can ACK before halting.
	 */
	list_for_each_entry(cpu, &cpu_list, node) {
		if(cpu->apic_id == self_apic_id
				|| !(atomic_load(&cpu->flags, ATOMIC_ACQUIRE) & CPU_DIAG_READY))
			continue;
		atomic_store(&cpu->fatal_stop_acknowledged, 0, ATOMIC_RELAXED);
		atomic_store(&cpu->fatal_stop_targeted, 1, ATOMIC_RELEASE);
		targets++;
	}

	/*
	 * xAPIC serializes ICR writes with a fixed spin bound;
	 * x2APIC MSR writes are architecturally serialized and have no pending bit.
	 * The emergency path never takes a normal lock or depends on clocksource.
	 */
	list_for_each_entry(cpu, &cpu_list, node) {
		if(!atomic_load(&cpu->fatal_stop_targeted, ATOMIC_ACQUIRE))
			continue;
		if(mmio_base) {
			uint32_t spins = APIC_FATAL_ACK_SPIN_LIMIT;
			while((apic_read32(APIC_REG_ICR) & APIC_ICR_SEND_PENDING)
					&& --spins != 0)
				asm volatile("pause");
			if(apic_read32(APIC_REG_ICR) & APIC_ICR_SEND_PENDING) {
				result.delivery_failed = true;
				break;
			}
		}
		uint32_t destination = mmio_base ? cpu->apic_id << 24 : cpu->apic_id;
		apic_write64(APIC_REG_ICR,
			((uint64_t)destination << 32) | (IPI_NMI << 8));
	}

	uint32_t spins = APIC_FATAL_ACK_SPIN_LIMIT;
	while(atomic_load(&fatal_stop_acks, ATOMIC_ACQUIRE) < targets
			&& --spins != 0)
		asm volatile("pause");
	result.targets = targets;
	result.acknowledgements = atomic_load(&fatal_stop_acks, ATOMIC_ACQUIRE);
	atomic_store(&fatal_stop_state, APIC_FATAL_STOP_TERMINAL, ATOMIC_RELEASE);
	return result;
}

uint32_t apic_get_self_id() {
	uint32_t id = apic_read32(APIC_REG_ID);

	return mmio_base ? id >> 24 : id;
}

bool apic_uses_x2apic(void) {
	return mmio_base == 0;
}

void apic_start_timer() {
	__asm__ volatile("cli");

	apic_write32(APIC_REG_TIMER_DIVIDE, APIC_TIMER_DIVIDE_BY_ONE);
	apic_write32(APIC_REG_TIMER_INITIAL_COUNT, UINT32_MAX);

	clocksource_busywait(APIC_TIMER_INTERVAL);

	uint32_t tick = UINT32_MAX - apic_read32(APIC_REG_TIMER_CURRENT_COUNT);
	if(tick == 0)
		panic("apic: timer calibration produced a zero initial count");

	apic_write_lvt(LVT_IDX_TIMER,
		INTERRUPT_VECTOR_APIC_TIMER | APIC_LVT_TIMER_PERIODIC);

	apic_write32(APIC_REG_TIMER_DIVIDE, APIC_TIMER_DIVIDE_BY_ONE);

	__asm__ volatile("sti");

	apic_write32(APIC_REG_TIMER_INITIAL_COUNT, tick);
}
