#include <kernel/apic.h>
#include <kernel/io.h>
#include <kernel/cpu.h>
#include <kernel/clocksource.h>
#include <kernel/log.h>

#include <mm/vmem.h>

#include <utils/memutils.h>
#include <utils/debug.h>

#include <uacpi/tables.h>
#include <uacpi/acpi.h>

#include <cpuid.h>

#define MSR_APIC_BASE_ENABLE_X2APIC BIT(10)
#define MSR_APIC_BASE_ENABLE_APIC BIT(11)

static uintptr_t mmio_base = 0;

void apic_init() {
	uacpi_table tbl;
	if(uacpi_unlikely_error(uacpi_table_find_by_signature("APIC", &tbl)))
		panic("apic: can't get MADT table from acpi");

	struct acpi_madt *madt = tbl.ptr;
	mmio_base = vmem_higher_half(madt->local_interrupt_controller_address);

	struct acpi_entry_hdr *end = (struct acpi_entry_hdr *)((uintptr_t)madt->entries
		+ madt->hdr.length - sizeof(struct acpi_madt));
	for(struct acpi_entry_hdr *mentry = madt->entries; mentry < end;
			mentry = (struct acpi_entry_hdr *)((uintptr_t)mentry + mentry->length)) {
		switch(mentry->type) {
			case ACPI_MADT_ENTRY_TYPE_LAPIC: {
				struct acpi_madt_lapic *lapic = (struct acpi_madt_lapic *)mentry;
				debug_msg("apic: madt_lapic: new processor 0x%x", lapic->uid);
				cpu_register(lapic->id, lapic->uid, lapic->flags);
				break;
			}
			case ACPI_MADT_ENTRY_TYPE_LOCAL_X2APIC: {
				struct acpi_madt_x2apic *lx2apic =
					(struct acpi_madt_x2apic *)mentry;
				debug_msg("apic: madt_x2apic: new processor 0x%x", lx2apic->uid);
				cpu_register(lx2apic->id, lx2apic->uid, lx2apic->flags);
				break;
			}
		}
	}

	//	禁用传统PIC
	io_write8(0x21, 0xff);
	io_write8(0xa1, 0xff);

	for(uint64_t i = 0; i < 6; ++i) apic_write_lvt(i, 0x10000);

	uint64_t apic_msr = io_rdmsr(MSR_APIC_BASE);

	// 如果x2apic存在 就尝试启用
	uint32_t ecx, tmp;
	__cpuid(1, tmp, tmp, ecx, tmp);
	if(ecx & BIT(21)) apic_msr |= MSR_APIC_BASE_ENABLE_X2APIC;

	io_wrmsr(MSR_APIC_BASE, apic_msr | MSR_APIC_BASE_ENABLE_APIC);
	apic_msr = io_rdmsr(MSR_APIC_BASE);

	if((apic_msr & MSR_APIC_BASE_ENABLE_APIC) == 0)
		panic("apic: unable to enable xAPIC");

	if(apic_msr & MSR_APIC_BASE_ENABLE_X2APIC) {
		debug_msg("apic: using x2APIC");
		mmio_base = 0;
	} else {
		debug_msg("apic: using xAPIC");
	}

	apic_write32(0xf0, 0x1ff);
}

uint32_t apic_ap_init() {
	uint64_t apic_msr = io_rdmsr(MSR_APIC_BASE);

	if(!mmio_base) apic_msr |= MSR_APIC_BASE_ENABLE_X2APIC;

	io_wrmsr(MSR_APIC_BASE, apic_msr | MSR_APIC_BASE_ENABLE_APIC);
	apic_msr = io_rdmsr(MSR_APIC_BASE);

	if((apic_msr & MSR_APIC_BASE_ENABLE_APIC) == 0)
		panic("apic: unable to enable xAPIC on ap 0x%x", apic_get_self_id());

	for(uint64_t i = 0; i < 6; ++i) apic_write_lvt(i, 0x10000);

	apic_write32(APIC_REG_SVR, 0x1ff);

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

uint64_t apic_read64(uint32_t reg) {
	if(mmio_base) {
		return ((uint64_t)mmio_read32(mmio_base, reg + 0x10) << 32)
					 | mmio_read32(mmio_base, reg);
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
	if(mmio_base) apic_id <<= 24;

	apic_write64(APIC_REG_ICR,
							 ((uint64_t)apic_id << 32) | (ipi_type << 8) | vector);

	if(mmio_base) {
		while(apic_read32(APIC_REG_ICR) & BIT(12)) __asm__ volatile("pause");
	}
}

uint32_t apic_get_self_id() {
	uint32_t id = apic_read32(APIC_REG_ID);

	return mmio_base ? id >> 24 : id;
}

void apic_start_timer() {
	__asm__ volatile("cli");

	apic_write32(0x3e0, 0b1011);	// 除数为1
	apic_write32(0x380, ~0u);			// 清零计时器

	clocksource_busywait(APIC_TIMER_INTERVAL);

	uint32_t tick = 0xffffffff - apic_read32(0x390);

	apic_write_lvt(LVT_IDX_TIMER, 0x20 | BIT(17));	// 时钟中断为irq 0x20

	apic_write32(0x3e0, 0b1011);	// 再次设置除数为1

	__asm__ volatile("sti");

	apic_write32(0x380, tick);	// 开始计时
}