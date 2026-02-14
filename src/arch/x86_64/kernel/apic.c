#include <kernel/apic.h>
#include <kernel/io.h>
#include <kernel/cpu.h>

#include <mm/vmem.h>

#include <acpi/acpi.h>
#include <acpi/hpet.h>

#include <drv/serial.h>

#include <utils/memutils.h>
#include <utils/debug.h>

#include <cpuid.h>

#define MADT_LAPIC (0)
#define MADT_IOAPIC (1)
#define MADT_IOAPIC_INTSRC_OVERRIDE (2)
#define MADT_IOAPIC_NMI_SRC (3)
#define MADT_LAPIC_NMI_SRC (4)
#define MADT_LAPIC_ADDR_OVERRIDE (5)
#define MADT_LX2APIC (9)
#define MADT_LX2APIC_NMI_SRC (10)

#define MSR_APIC_BASE_ENABLE_X2APIC BIT(10)
#define MSR_APIC_BASE_ENABLE_APIC BIT(11)

uintptr_t apic_base = 0;
uintptr_t ioapic_base = 0;

typedef struct __packed {
	uint8_t type;
	uint8_t length;
} madt_entry_t;

typedef struct __packed {
	acpi_table_header_t header;
	uint32_t lapic_base;
	uint32_t flags;
	madt_entry_t entries[0];
} acpi_madt_t;

typedef struct __packed {
	madt_entry_t header;
	uint8_t acpi_processor_id;
	uint8_t apic_id;
	uint32_t flags;
} madt_lapic_t;

typedef struct __packed {
	madt_entry_t header;
	uint8_t acpi_processor_id;
	uint16_t flags;
	uint8_t apic_lint_n;
} madt_lapic_nmi_src_t;

typedef struct __packed {
	madt_entry_t header;
	uint8_t ioapic_id;
	uint8_t reserved;
	uint32_t ioapic_base;
	uint32_t gsi_base;
} madt_ioapic_t;

typedef struct __packed {
	madt_entry_t header;
	uint8_t irq_bus;
	uint8_t irq_src;
	uint32_t gsi;
	uint16_t flags;
} madt_ioapic_int_src_t;

typedef struct __packed {
	madt_entry_t header;
	uint16_t flags;
	uint32_t gsi;
} madt_ioapic_nmi_src_t;

typedef struct __packed {
	madt_entry_t header;
	uint16_t reserved;
	uint32_t x2apic_id;
	uint32_t flags;
	uint32_t acpi_processor_id;
} madt_lx2apic_t;

typedef struct __packed {
	madt_entry_t header;
	uint16_t flags;
	uint32_t acpi_processor_id;
	uint8_t x2apic_lint_n;
	uint8_t reserved[3];
} madt_lx2apic_nmi_src_t;

static bool is_kvm_guest(void) {
	unsigned int eax, ebx, ecx, edx;
	char vendor[13];

	__cpuid(0x40000000, eax, ebx, ecx, edx);
	*(unsigned int *)(vendor) = ebx;
	*(unsigned int *)(vendor + 4) = ecx;
	*(unsigned int *)(vendor + 8) = edx;
	vendor[12] = 0;

	return (memcmp(vendor, "KVMKVMKVM", 9) == 0);
}

void apic_init() {
	acpi_madt_t *madt = (acpi_madt_t *)acpi_get_table("APIC");

	apic_base = vmem_higher_half(madt->lapic_base);

	int length = madt->header.length - sizeof(acpi_madt_t);
	for(madt_entry_t *mentry = madt->entries; length > 0;
			length -= mentry->length) {
		debug_msg("madt: entry type %d", mentry->type);
		switch(mentry->type) {
			case MADT_IOAPIC:
				ioapic_base = vmem_higher_half(((madt_ioapic_t *)mentry)->ioapic_base);
				break;
			case MADT_LAPIC:
				madt_lapic_t *lapic = (madt_lapic_t *)mentry;
				debug_msg("acpi: madt_lapic: new processor 0x%x",
									lapic->acpi_processor_id);
				cpu_register(lapic->acpi_processor_id, lapic->apic_id, lapic->flags);
				break;
			case MADT_LX2APIC:
				madt_lx2apic_t *lx2apic = (madt_lx2apic_t *)mentry;
				debug_msg("acpi: madt_lx2apic: new processor 0x%x",
									lx2apic->acpi_processor_id);
				cpu_register(lx2apic->acpi_processor_id, lx2apic->x2apic_id,
										 lx2apic->flags);
				break;
				// case MADT_LAPIC_NMI_SRC:
				// 	madt_lapic_nmi_src_t *lapic_nmi = (madt_lapic_nmi_src_t *)mentry;
				// 	debug_msg(
				// 			"acpi: madt_lapic_nmi_src: nmi[%d, flags 0x%x] => processor
				// 0x%x", 			lapic_nmi->apic_lint_n, lapic_nmi->flags,
				// 			lapic_nmi->acpi_processor_id);
				// 	break;
				// case MADT_LX2APIC_NMI_SRC:
				// 	madt_lx2apic_nmi_src_t *lx2apic_nmi = (madt_lx2apic_nmi_src_t
				// *)mentry; 	debug_msg( 			"acpi: madt_lx2apic_nmi_src: nmi[%d, flags 0x%x]
				// => processor 0x%x", 			lx2apic_nmi->x2apic_lint_n, lx2apic_nmi->flags,
				// 			lx2apic_nmi->acpi_processor_id);
				// 	break;
				// case MADT_IOAPIC_INTSRC_OVERRIDE:
				// 	madt_ioapic_int_src_t *ioapic_int = (madt_ioapic_int_src_t *)mentry;
				// 	debug_msg(
				// 			"acpi: madt_ioapic_int_src: irq[%d:%d, flags 0x%x] => gsi 0x%x",
				// 			ioapic_int->irq_bus, ioapic_int->irq_src, ioapic_int->flags,
				// 			ioapic_int->gsi);
				// 	break;
				// case MADT_IOAPIC_NMI_SRC:
				// 	madt_ioapic_nmi_src_t *ioapic_nmi = (madt_ioapic_nmi_src_t *)mentry;
				// 	debug_msg("acpi: madt_ioapic_nmi_src: nmi[%d, flags 0x%x] =>
				// ioapic", 						ioapic_nmi->gsi, ioapic_nmi->flags); 	break;
		}
		mentry = (madt_entry_t *)((uintptr_t)mentry + mentry->length);
	}

	//	禁用传统PIC
	io_write8(0x21, 0xff);
	io_write8(0xa1, 0xff);

	for(uint64_t i = 0; i < 6; ++i) apic_write_lvt(i, 0x10000);

	uint64_t apic_msr = io_rdmsr(MSR_APIC_BASE);

	// 如果x2apic存在 就尝试启用
	uint32_t ecx, tmp;
	__cpuid(1, tmp, tmp, ecx, tmp);
	if(ecx & BIT(21)) {
		if(is_kvm_guest()) {
			debug_msg("apic: will not use x2apic in kvm guest(unimplemented)");
		} else {
			apic_msr |= MSR_APIC_BASE_ENABLE_X2APIC;
		}
	}

	io_wrmsr(0x1b, apic_msr | MSR_APIC_BASE_ENABLE_APIC);
	apic_msr = io_rdmsr(0x1b);

	if((apic_msr & MSR_APIC_BASE_ENABLE_APIC) == 0)
		panic("apic: unable to enable xAPIC");

	if(apic_msr & MSR_APIC_BASE_ENABLE_X2APIC) {
		debug_msg("apic: using x2APIC");
		apic_base = 0;
	} else {
		debug_msg("apic: using xAPIC");
	}

	apic_write32(0xf0, 0x1ff);

	// processor_get_current()->attribute |= PROCESSOR_BSP;
}

uint32_t apic_ap_init() {
	uint64_t apic_msr = io_rdmsr(0x1b);

	if(!apic_base) apic_msr |= MSR_APIC_BASE_ENABLE_X2APIC;

	io_wrmsr(0x1b, apic_msr | MSR_APIC_BASE_ENABLE_APIC);
	apic_msr = io_rdmsr(0x1b);

	if((apic_msr & MSR_APIC_BASE_ENABLE_APIC) == 0)
		panic("apic: unable to enable xAPIC on ap 0x%x", apic_get_self_id());

	for(uint64_t i = 0; i < 6; ++i) apic_write_lvt(i, 0x10000);

	apic_write32(APIC_REG_SVR, 0x1ff);

	return apic_get_self_id();
}

void apic_write32(uint32_t reg, uint32_t val) {
	if(apic_base) {
		mmio_write32(apic_base, reg, val);
	} else {
		io_wrmsr(0x800 + (reg >> 4), val);
	}
}

void apic_write64(uint32_t reg, uint64_t val) {
	if(apic_base) {
		mmio_write32(apic_base, reg + 0x10, val >> 32);
		mmio_write32(apic_base, reg, val);
	} else {
		io_wrmsr(0x800 + (reg >> 4), val);
	}
}

uint32_t apic_read32(uint32_t reg) {
	if(apic_base) {
		return mmio_read32(apic_base, reg);
	} else {
		return io_rdmsr(0x800 + (reg >> 4));
	}
}

uint64_t apic_read64(uint32_t reg) {
	if(apic_base) {
		return ((uint64_t)mmio_read32(apic_base, reg + 0x10) << 32)
					 | mmio_read32(apic_base, reg);
	} else {
		return io_rdmsr(0x800 + (reg >> 4));
	}
}

uint32_t apic_read_lvt(uint32_t index) {
	return apic_read32(0x320 + (index << 4));
}

void apic_write_lvt(uint32_t index, uint32_t val) {
	apic_write32(0x320 + (index << 4), val);
}

void apic_mask_lvt(uint32_t index, bool enable) {
	uint32_t lvt = apic_read_lvt(index);

	apic_write_lvt(index, enable ? lvt & ~BIT(16) : lvt | BIT(16));
}

void apic_send_ipi(uint32_t apic_id, uint32_t ipi_type, uint8_t vector) {
	if(apic_base) apic_id <<= 24;

	apic_write64(APIC_REG_ICR,
							 ((uint64_t)apic_id << 32) | (ipi_type << 8) | vector);

	if(apic_base) {
		while(apic_read32(APIC_REG_ICR) & BIT(12)) { __asm__ volatile("pause"); }
	}
}

uint32_t apic_get_self_id() {
	uint32_t id = apic_read32(APIC_REG_ID);

	return apic_base ? id >> 24 : id;
}

void apic_start_timer() {
	__asm__ volatile("cli");

	apic_write32(0x3e0, 0b1011);	// 除数为1
	apic_write32(0x380, ~0u);			// 清零计时器

	hpet_sleep(APIC_TIMER_INTERVAL);

	uint32_t tick = 0xffffffff - apic_read32(0x390);

	apic_write_lvt(LVT_IDX_TIMER, 0x20 | BIT(17));	// 时钟中断为irq 0x20

	apic_write32(0x3e0, 0b1011);	// 再次设置除数为1

	__asm__ volatile("sti");

	apic_write32(0x380, tick);	// 开始计时
}