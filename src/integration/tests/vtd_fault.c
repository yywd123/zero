#include <integration/framework.h>

#include <kernel/apic.h>
#include <kernel/clocksource.h>
#include <kernel/intr.h>
#include <kernel/log.h>
#include <kernel/paging.h>
#include <kernel/panic.h>
#include <kernel/vtd.h>

#include <drv/pci.h>

#include <mm/buddy.h>
#include <mm/pmem.h>
#include <mm/vmem.h>

#include <utils/memutils.h>

#define AHCI_PORT_BASE 0x100U
#define AHCI_PORT_STRIDE 0x80U
#define AHCI_GHC_HR BIT(0)
#define AHCI_GHC_IE BIT(1)
#define AHCI_GHC_AE BIT(31)
#define AHCI_PORT_CLB 0x00U
#define AHCI_PORT_CLBU 0x04U
#define AHCI_PORT_FB 0x08U
#define AHCI_PORT_FBU 0x0cU
#define AHCI_PORT_IS 0x10U
#define AHCI_PORT_IE 0x14U
#define AHCI_PORT_CMD 0x18U
#define AHCI_PORT_SIG 0x24U
#define AHCI_PORT_SSTS 0x28U
#define AHCI_PORT_SERR 0x30U
#define AHCI_PORT_SACT 0x34U
#define AHCI_PORT_CI 0x38U
#define AHCI_CMD_ST BIT(0)
#define AHCI_CMD_FRE BIT(4)
#define AHCI_CMD_FR BIT(14)
#define AHCI_CMD_CR BIT(15)
#define AHCI_SSTS_DET_MASK 0x0fU
#define AHCI_SSTS_DET_READY 0x03U
#define AHCI_SIG_ATA 0x00000101U
#define AHCI_SIG_ATAPI 0x00000100U

#define VTD_FAULT_EPOCH_COUNT 2U
#define VTD_FAULT_WAIT_NS 5000000000ULL
#define VTD_FAULT_QUIET_WINDOW_NS 50000000ULL
#define VTD_FAULT_EOI_STABLE_NS 50000000ULL

typedef struct ahci_cmd_header {
	uint16_t flags;
	uint16_t prdtl;
	uint32_t prdbc;
	uint32_t ctba;
	uint32_t ctbau;
	uint32_t reserved[4];
} ahci_cmd_header_t;

typedef struct ahci_prdt_entry {
	uint32_t dba;
	uint32_t dbau;
	uint32_t reserved;
	uint32_t dbc;
} ahci_prdt_entry_t;

static volatile uint8_t *g_ahci_base;
static uint16_t g_ahci_requester;
static uint8_t g_ahci_port;
static uint8_t g_ahci_device;
static uint8_t g_ahci_function;
static bool g_ahci_prepared;
static vtd_fault_runtime_t g_snapshot;

static uint32_t ahci_port_offset(uint8_t port) {
	return AHCI_PORT_BASE + (uint32_t)port * AHCI_PORT_STRIDE;
}

static inline uint32_t ahci_read32(volatile uint8_t *base, uint32_t offset) {
	return *(volatile uint32_t *)(base + offset);
}

static inline void ahci_write32(volatile uint8_t *base, uint32_t offset,
		uint32_t value) {
	*(volatile uint32_t *)(base + offset) = value;
	(void)*(volatile uint32_t *)(base + offset);
}

static int wait_command_bits(volatile uint8_t *base, uint32_t offset,
		uint32_t mask, uint32_t expected, uint64_t timeout_ns) {
	uint64_t started = clocksource_ns();
	while((ahci_read32(base, offset) & mask) != expected) {
		if(clocksource_ns() - started >= timeout_ns)
			return -ETIMEDOUT;
		asm volatile("pause");
	}
	return 0;
}

static int pci_set_bus_master(bool enable) {
	uint32_t command = pci_read_config_segment(0, 0, g_ahci_device,
		g_ahci_function, PCI_CONFIG_COMMAND, 2);
	if(command == UINT32_MAX || (command & 0xffffU) == 0xffffU)
		return -EIO;
	uint16_t value = (uint16_t)command;
	if(enable)
		value |= PCI_COMMAND_BUS_MASTER;
	else
		value &= (uint16_t)~PCI_COMMAND_BUS_MASTER;
	pci_write_config_segment(0, 0, g_ahci_device, g_ahci_function,
		PCI_CONFIG_COMMAND, value, 2);
	uint32_t readback = pci_read_config_segment(0, 0, g_ahci_device,
		g_ahci_function, PCI_CONFIG_COMMAND, 2);
	if(readback == UINT32_MAX || (readback & 0xffffU) == 0xffffU)
		return -EIO;
	bool mastered = (readback & PCI_COMMAND_BUS_MASTER) != 0;
	if(mastered != enable)
		return -EIO;
	return 0;
}

/*
 * 在 runner 记录起始页之前完成 AHCI BAR 的 UC 重映射。
 * paging_direct_map_set_uc() 可能拆分 2 MiB direct-map 大页，产生永久页表页；
 * 这些页必须计入测试页基线，不能在单个用例里造成页泄漏。
 */
int integration_test_vtd_fault_prepare(void) {
	if(g_ahci_prepared)
		return 0;
	for(uint8_t device = 0; device < 32; ++device) {
		for(uint8_t function = 0; function < 8; ++function) {
			uint32_t id = pci_read_config_segment(0, 0, device, function,
				0x00, 4);
			if(id == UINT32_MAX || (uint16_t)id == 0xffffU)
				continue;
			uint32_t class_register = pci_read_config_segment(0, 0,
				device, function, 0x08, 4);
			uint8_t class_code = (uint8_t)(class_register >> 24);
			uint8_t subclass = (uint8_t)(class_register >> 16);
			uint8_t prog_if = (uint8_t)(class_register >> 8);
			if(class_code != 0x01 || subclass != 0x06
					|| prog_if != 0x01)
				continue;
			uint32_t bar = pci_read_config_segment(0, 0, device,
				function, 0x24, 4);
			if(bar == UINT32_MAX || (bar & 0x1U) != 0)
				continue;
			uintptr_t bar_address = (uintptr_t)(bar & ~0x0fU);
			if(bar_address == 0)
				continue;
			uintptr_t uc_address = 0;
			if(paging_direct_map_set_uc(bar_address, MEM_4K,
					&uc_address) != 0)
				continue;
			volatile uint8_t *base = (volatile uint8_t *)uc_address;
			uint32_t pci_command = pci_read_config_segment(0, 0,
				device, function, PCI_CONFIG_COMMAND, 2);
			if(pci_command == UINT32_MAX
					|| (pci_command & 0xffffU) == 0xffffU)
				continue;
			/* 先启用 memory decode，同时保持 Bus Master 关闭。 */
			uint16_t command = (uint16_t)pci_command;
			command |= PCI_COMMAND_MEMORY_SPACE;
			command &= (uint16_t)~PCI_COMMAND_BUS_MASTER;
			pci_write_config_segment(0, 0, device, function,
				PCI_CONFIG_COMMAND, command, 2);
			uint32_t command_readback = pci_read_config_segment(0, 0,
				device, function, PCI_CONFIG_COMMAND, 2);
			if(command_readback == UINT32_MAX
					|| (command_readback & 0xffffU) == 0xffffU
					|| (command_readback & PCI_COMMAND_MEMORY_SPACE) == 0
					|| (command_readback & PCI_COMMAND_BUS_MASTER) != 0)
				continue;
			for(uint8_t port = 0; port < 6; ++port) {
				uint32_t port_offset = ahci_port_offset(port);
				uint32_t ssts = ahci_read32(base, port_offset
					+ AHCI_PORT_SSTS);
				if((ssts & AHCI_SSTS_DET_MASK) != AHCI_SSTS_DET_READY)
					continue;
				uint32_t signature = ahci_read32(base,
					port_offset + AHCI_PORT_SIG);
				if(signature != AHCI_SIG_ATA
						&& signature != AHCI_SIG_ATAPI)
					continue;
				/*
				 * 注入前预检：PxCMD.ST=0、PxCI=0、PxSACT=0。
				 * 此时 Bus Master 已关闭，确认该 function 没有活动
				 * DMA 后再允许后续 epoch 打开 Bus Master。
				 */
				uint32_t port_cmd = ahci_read32(base, port_offset
					+ AHCI_PORT_CMD);
				uint32_t port_ci = ahci_read32(base, port_offset
					+ AHCI_PORT_CI);
				uint32_t port_sact = ahci_read32(base, port_offset
					+ AHCI_PORT_SACT);
				if((port_cmd & AHCI_CMD_ST) != 0 || port_ci != 0
						|| port_sact != 0)
					continue;
				uint32_t ghc = ahci_read32(base, 0x04);
				ghc &= ~AHCI_GHC_IE;
				ghc |= AHCI_GHC_AE;
				ahci_write32(base, 0x04, ghc);
				if((ahci_read32(base, 0x04) & AHCI_GHC_AE) == 0)
					continue;
				g_ahci_base = base;
				g_ahci_requester = (uint16_t)(((uint16_t)device << 3)
					| (uint16_t)function);
				g_ahci_port = port;
				g_ahci_device = device;
				g_ahci_function = function;
				g_ahci_prepared = true;
				return 0;
			}
		}
	}
	return -ENODEV;
}

static void dump_fault_diagnostics(uint8_t vector, int stage) {
	if(g_ahci_base) {
		uint32_t port_offset = ahci_port_offset(g_ahci_port);
		printk("vtd-fault: stage=%d ahci ghc=%x cmd=%x ci=%x sact=%x "
			"is=%x tfd=%x serr=%x ssts=%x clb=%x/%x fb=%x/%x "
			"vector=%x\n",
			stage,
			(unsigned)ahci_read32(g_ahci_base, 0x04),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CMD),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CI),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_SACT),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_IS),
			(unsigned)ahci_read32(g_ahci_base, port_offset + 0x20U),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_SERR),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_SSTS),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CLB),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CLBU),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_FB),
			(unsigned)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_FBU),
			(unsigned)vector);
	}
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(plan && plan->unit_count > 0) {
		volatile uint32_t *vtd = (volatile uint32_t *)vmem_higher_half(
			plan->units[0].register_base);
		printk("vtd-fault: fsts=%x fectl=%x fedata=%x feaddr=%x\n",
			(unsigned)vtd[VTD_REGISTER_FAULT_STATUS_OFFSET / 4U],
			(unsigned)vtd[VTD_FAULT_EVENT_CONTROL_OFFSET / 4U],
			(unsigned)vtd[VTD_FAULT_EVENT_DATA_OFFSET / 4U],
			(unsigned)vtd[VTD_FAULT_EVENT_ADDRESS_OFFSET / 4U]);
	}
	vtd_fault_runtime_t *runtime = &g_snapshot;
	if(vtd_runtime_fault_runtime_read(0, runtime) == 0) {
		uint64_t generation = 0;
		(void)intr_eoi_generation(vector, &generation);
		printk("vtd-fault: runtime interrupts=%lu log=%zu failstop=%d "
			"eoi=%lu pending=%d in_service=%d\n",
			(unsigned long)runtime->interrupt_count,
			runtime->log.count, (int)runtime->fail_stop,
			(unsigned long)generation,
			(int)apic_vector_pending(vector),
			(int)apic_vector_in_service(vector));
	}
}

static int read_fault_event_control(uint32_t *control) {
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(!control || !plan || plan->unit_count == 0) return -EINVAL;
	volatile uint32_t *vtd = (volatile uint32_t *)vmem_higher_half(
		plan->units[0].register_base);
	*control = vtd[VTD_FAULT_EVENT_CONTROL_OFFSET / 4U];
	return 0;
}

static int read_fault_status(uint32_t *status) {
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(!status || !plan || plan->unit_count == 0) return -EINVAL;
	volatile uint32_t *vtd = (volatile uint32_t *)vmem_higher_half(
		plan->units[0].register_base);
	*status = vtd[VTD_REGISTER_FAULT_STATUS_OFFSET / 4U];
	return 0;
}

static int ahci_idle_precheck(void) {
	if(!g_ahci_base) return -ENODEV;
	if(pci_set_bus_master(false) != 0) return -EIO;
	uint32_t port_offset = ahci_port_offset(g_ahci_port);
	uint32_t command = ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CMD);
	uint32_t ci = ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CI);
	uint32_t sact = ahci_read32(g_ahci_base, port_offset
		+ AHCI_PORT_SACT);
	if((command & AHCI_CMD_ST) != 0 || ci != 0 || sact != 0)
		return -EBUSY;
	return 0;
}

/*
 * 触发后的 producer-quiescent cut：
 * 1) PxCMD.ST=0 + readback；2) GHC.HR + bounded poll HR=0；
 * 3) PxCMD.ST/PxCI/PxSACT readback；4) Bus Master disable + readback；
 * 5) 复位完成后通过 UC 别名读回 AHCI status/BAR 观察点。
 */
static int ahci_stop_reset_cut(void) {
	uint32_t port_offset = ahci_port_offset(g_ahci_port);
	uint32_t command = ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CMD);
	command &= ~(AHCI_CMD_ST | AHCI_CMD_FRE);
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_CMD, command);
	if((ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CMD)
			& AHCI_CMD_ST) != 0)
		return -EIO;

	uint32_t ghc = ahci_read32(g_ahci_base, 0x04);
	ahci_write32(g_ahci_base, 0x04, ghc | AHCI_GHC_HR);
	int ret = wait_command_bits(g_ahci_base, 0x04, AHCI_GHC_HR, 0,
		100000000ULL);
	if(ret != 0) return ret;

	uint32_t port_cmd = ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CMD);
	uint32_t port_ci = ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CI);
	uint32_t port_sact = ahci_read32(g_ahci_base, port_offset
		+ AHCI_PORT_SACT);
	if((port_cmd & AHCI_CMD_ST) != 0 || port_ci != 0 || port_sact != 0)
		return -EIO;

	ret = pci_set_bus_master(false);
	if(ret != 0) return ret;

	/* reset 后 UC alias 的 status/BAR 观察点读回。 */
	(void)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_SSTS);
	(void)ahci_read32(g_ahci_base, 0x04);
	(void)ahci_read32(g_ahci_base, port_offset + AHCI_PORT_CMD);
	return 0;
}

static int trigger_one_epoch(uint8_t *vector, uintptr_t *out_iova) {
	if(!g_ahci_prepared || !vector || !out_iova) return -ENODEV;
	int ret = ahci_idle_precheck();
	if(ret != 0) return ret;

	uint32_t port_offset = ahci_port_offset(g_ahci_port);
	page_t *page = buddy_alloc(ZONE_DMA32, 1);
	if(!page) return -ENOMEM;
	uintptr_t physical = pmem_paddr_from_page(page);
	uint8_t *virtual = (uint8_t *)vmem_higher_half_from_page(page);
	const uintptr_t clb_physical = physical;
	const uintptr_t fb_physical = physical + 0x400U;
	const uintptr_t ct_physical = physical + 0x800U;
	const uintptr_t data_physical = physical + 0x1000U;
	*out_iova = clb_physical;
	memset(virtual, 0, 8192);

	ahci_cmd_header_t *header = (ahci_cmd_header_t *)virtual;
	header->flags = 5U;
	header->prdtl = 1U;
	header->ctba = (uint32_t)ct_physical;
	header->ctbau = (uint32_t)(ct_physical >> 32);

	uint8_t *command_table = virtual + 0x800U;
	uint8_t *cfis = command_table;
	cfis[0] = 0x27U;
	cfis[1] = 0x80U;
	cfis[2] = 0x25U;
	cfis[7] = 0x40U;
	cfis[12] = 1U;
	ahci_prdt_entry_t *prdt = (ahci_prdt_entry_t *)(command_table + 0x80U);
	prdt->dba = (uint32_t)data_physical;
	prdt->dbau = (uint32_t)(data_physical >> 32);
	prdt->dbc = 512U - 1U;

	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_CLB,
		(uint32_t)clb_physical);
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_CLBU,
		(uint32_t)(clb_physical >> 32));
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_FB,
		(uint32_t)fb_physical);
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_FBU,
		(uint32_t)(fb_physical >> 32));
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_IE, 0);
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_IS, UINT32_MAX);
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_SERR, UINT32_MAX);

	uint32_t ghc = ahci_read32(g_ahci_base, 0x04);
	ghc &= ~AHCI_GHC_IE;
	ghc |= AHCI_GHC_AE;
	ahci_write32(g_ahci_base, 0x04, ghc);
	if((ahci_read32(g_ahci_base, 0x04) & AHCI_GHC_AE) == 0) {
		ret = -EIO;
		goto out;
	}

	vtd_fault_readiness_receipt_t readiness;
	ret = vtd_runtime_fault_readiness_receipt_read(&readiness);
	if(ret != 0 || readiness.unit_count == 0) {
		ret = -EINVAL;
		goto out;
	}
	*vector = readiness.vectors[0];

	ret = pci_set_bus_master(true);
	if(ret != 0) goto out;
	asm volatile("mfence" ::: "memory");
	/*
	 * QEMU 的 AHCI 在写 PxCMD.ST/FRE 时就通过 IOMMU 映射 CLB/FIS；
	 * deny-all 下这次映射失败本身就是真实 DMA translation fault。
	 */
	uint32_t port_command = ahci_read32(g_ahci_base, port_offset
		+ AHCI_PORT_CMD);
	port_command &= ~(AHCI_CMD_ST | AHCI_CMD_FRE);
	port_command |= AHCI_CMD_FRE | AHCI_CMD_ST;
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_CMD, port_command);
	ahci_write32(g_ahci_base, port_offset + AHCI_PORT_CI, 1U);
	asm volatile("mfence" ::: "memory");

	/* 固定顺序 stop/reset/readback/disable/readback/UC readback。 */
	ret = ahci_stop_reset_cut();
out:
	if(ret != 0)
		(void)ahci_stop_reset_cut();
	buddy_free(page);
	return ret;
}

static bool fault_records_explainable(const vtd_fault_runtime_t *runtime,
		size_t baseline_count, uintptr_t expected_iova,
		uint64_t expected_epoch) {
	bool has_matching_access = false;
	if(baseline_count > runtime->log.count) return false;
	if(runtime->log.count == baseline_count) return false;
	if(runtime->log.current_epoch != expected_epoch) {
		printk("vtd-fault: epoch mismatch runtime=%lu expected=%lu\n",
			(unsigned long)runtime->log.current_epoch,
			(unsigned long)expected_epoch);
		return false;
	}
	for(size_t i = baseline_count; i < runtime->log.count; ++i) {
		vtd_fault_decoded_t decoded;
		const vtd_fault_record_t *record = &runtime->log.records[i];
		if(vtd_fault_decode(record->raw_low, record->raw_high,
				&decoded) != 0 || !decoded.present
				|| decoded.requester_id != g_ahci_requester
				|| record->epoch != expected_epoch) {
			printk("vtd-fault: record %zu reject present=%d rid=%04x "
				"write=%d reason=%u epoch=%lu expected=%lu\n",
				i, (int)decoded.present,
				(unsigned)decoded.requester_id,
				(int)decoded.is_write, (unsigned)decoded.reason,
				(unsigned long)record->epoch,
				(unsigned long)expected_epoch);
			return false;
		}
		if(decoded.is_write && decoded.fault_information == expected_iova)
			has_matching_access = true;
		printk("vtd-fault: record %zu epoch=%lu rid=%04x write=%d "
			"reason=%u info=%lx\n", i, (unsigned long)record->epoch,
			(unsigned)decoded.requester_id,
			(int)decoded.is_write, (unsigned)decoded.reason,
			(unsigned long)decoded.fault_information);
	}
	return has_matching_access;
}

static int wait_unmasked_delivery(uint8_t vector, uint64_t baseline_eoi,
		size_t baseline_log_count, uintptr_t expected_iova,
		uint64_t expected_epoch) {
	uint64_t deadline = clocksource_ns() + VTD_FAULT_WAIT_NS;
	uint64_t quiet_since = 0;
	uint64_t last_generation = 0;
	bool delivered = false;
	for(;;) {
		uint64_t now = clocksource_ns();
		uint64_t generation = 0;
		if(intr_eoi_generation(vector, &generation) != 0)
			generation = baseline_eoi;
		uint32_t control = 0;
		if(read_fault_event_control(&control) != 0)
			return -EIO;
		bool stable_vector = apic_vector_quiescent(vector);
		bool unmasked_idle = (control & VTD_FAULT_EVENT_MASKED) == 0
			&& (control & VTD_FAULT_EVENT_PENDING) == 0;
		if(!stable_vector || !unmasked_idle || generation != last_generation) {
			last_generation = generation;
			quiet_since = 0;
		} else if(generation > baseline_eoi) {
			delivered = true;
			if(quiet_since == 0)
				quiet_since = now;
			else if(now - quiet_since >= VTD_FAULT_EOI_STABLE_NS)
				break;
		}
		if(now >= deadline)
			return delivered ? -ETIMEDOUT : -ETIMEDOUT;
		asm volatile("pause");
	}
	vtd_fault_runtime_t *runtime = &g_snapshot;
	int ret = vtd_runtime_fault_runtime_read(0, runtime);
	if(ret != 0) return ret;
	if(runtime->fail_stop || runtime->log.overflowed
			|| runtime->log.hardware_overflow_count != 0
			|| runtime->interrupt_count == 0
			|| !fault_records_explainable(runtime,
				baseline_log_count, expected_iova, expected_epoch))
		return -EINVAL;
	uint32_t status = 0;
	if(read_fault_status(&status) != 0) return -EIO;
	if((status & (VTD_FAULT_STATUS_PPF | VTD_FAULT_STATUS_PFO)) != 0)
		return -EIO;
	return 0;
}

static int wait_masked_quiet(uint8_t vector) {
	uint64_t deadline = clocksource_ns() + VTD_FAULT_WAIT_NS;
	uint64_t quiet_since = 0;
	uint64_t last_generation = 0;
	for(;;) {
		uint64_t now = clocksource_ns();
		uint64_t generation = 0;
		if(intr_eoi_generation(vector, &generation) != 0)
			generation = last_generation;
		uint32_t control = 0;
		if(read_fault_event_control(&control) != 0)
			return -EIO;
		if(!apic_vector_quiescent(vector)
				|| (control & VTD_FAULT_EVENT_MASKED) == 0
				|| (control & VTD_FAULT_EVENT_PENDING) != 0
				|| generation != last_generation) {
			last_generation = generation;
			quiet_since = 0;
		} else {
			if(quiet_since == 0)
				quiet_since = now;
			else if(now - quiet_since >= VTD_FAULT_EOI_STABLE_NS)
				return 0;
		}
		if(now >= deadline)
			return -ETIMEDOUT;
		asm volatile("pause");
	}
}

static int run_fault_epoch(uint8_t *vector, uint64_t expected_epoch,
		uint64_t *out_eoi_before, uint64_t *out_eoi_after,
		size_t *out_log_before, size_t *out_log_after) {
	int stage = 0;
	int ret = 0;
	const vtd_fault_readiness_backend_t *backend = vtd_runtime_fault_backend();
	if(!backend || !backend->wait_quiet || !backend->mask
			|| !backend->initial_drain || !backend->unmask) {
		ret = -EINVAL;
		goto done;
	}
	uint64_t eoi_before = 0;
	size_t log_before = 0;
	size_t log_after_unmasked = 0;
	vtd_fault_runtime_t *snapshot = &g_snapshot;
	{
		ret = vtd_runtime_fault_runtime_read(0, snapshot);
		if(ret != 0) goto done;
		if(snapshot->fail_stop || snapshot->log.overflowed
				|| snapshot->log.current_epoch != expected_epoch) {
			ret = -EIO;
			goto done;
		}
		log_before = snapshot->log.count;
	}
	stage = 1;
	uint8_t epoch_vector = 0;
	/* 先记录基线，再触发；trigger 内部会启用 Bus Master 并完成 cut。 */
	{
		vtd_fault_readiness_receipt_t readiness;
		ret = vtd_runtime_fault_readiness_receipt_read(&readiness);
		if(ret != 0 || readiness.unit_count == 0) {
			ret = -EINVAL;
			goto done;
		}
		epoch_vector = readiness.vectors[0];
		if(*vector != 0 && *vector != epoch_vector) {
			ret = -EINVAL;
			goto done;
		}
		*vector = epoch_vector;
		if(intr_eoi_generation(epoch_vector, &eoi_before) != 0) {
			ret = -EINVAL;
			goto done;
		}
	}
	stage = 2;
	uintptr_t expected_iova = 0;
	ret = trigger_one_epoch(&epoch_vector, &expected_iova);
	if(ret != 0) goto done;
	stage = 3;
	ret = wait_unmasked_delivery(*vector, eoi_before, log_before,
		expected_iova, expected_epoch);
	if(ret != 0) goto done;
	stage = 4;
	ret = vtd_runtime_fault_runtime_read(0, snapshot);
	if(ret != 0) goto done;
	log_after_unmasked = snapshot->log.count;
	uint64_t eoi_after = 0;
	if(intr_eoi_generation(*vector, &eoi_after) != 0
			|| eoi_after <= eoi_before) {
		ret = -EIO;
		goto done;
	}

	stage = 5;
	ret = backend->mask(backend->private, 0);
	if(ret != 0) goto done;
	uint32_t control = 0;
	if(read_fault_event_control(&control) != 0
			|| (control & VTD_FAULT_EVENT_MASKED) == 0
			|| (control & VTD_FAULT_EVENT_PENDING) != 0) {
		ret = -EIO;
		goto done;
	}
	stage = 6;
	ret = wait_masked_quiet(*vector);
	if(ret != 0) goto done;
	ret = vtd_runtime_fault_runtime_read(0, snapshot);
	if(ret != 0) goto done;
	if(snapshot->fail_stop || snapshot->log.overflowed) {
		ret = -EIO;
		goto done;
	}
	size_t masked_log_count = snapshot->log.count;
	stage = 7;
	ret = backend->initial_drain(backend->private, 0);
	if(ret != 0) goto done;
	ret = vtd_runtime_fault_runtime_read(0, snapshot);
	if(ret != 0) goto done;
	if(snapshot->fail_stop || snapshot->log.count != masked_log_count) {
		ret = -EIO;
		goto done;
	}
	uint32_t status = 0;
	if(read_fault_status(&status) != 0
			|| (status & (VTD_FAULT_STATUS_PPF | VTD_FAULT_STATUS_PFO)) != 0) {
		ret = -EIO;
		goto done;
	}

	stage = 8;
	ret = backend->unmask(backend->private, 0);
	if(ret != 0) goto done;
	stage = 9;
	ret = backend->wait_quiet(backend->private, 0, *vector);
	if(ret != 0 || !apic_vector_quiescent(*vector)) {
		ret = ret != 0 ? ret : -EIO;
		goto done;
	}
	ret = vtd_runtime_fault_runtime_read(0, snapshot);
	if(ret != 0) goto done;
	if(snapshot->fail_stop
			|| snapshot->log.current_epoch != expected_epoch + 1) {
		ret = -EIO;
		goto done;
	}

	*out_eoi_before = eoi_before;
	*out_eoi_after = eoi_after;
	*out_log_before = log_before;
	*out_log_after = log_after_unmasked;
done:
	if(ret != 0)
		printk("vtd-fault: epoch stage=%d rc=%ld\n", stage, (long)ret);
	return ret;
}

static int64_t test_vtd_deny_all_active(void) {
	if(vtd_runtime_state() != VTD_RUNTIME_ACTIVE)
		return -EINVAL;
	vtd_activation_receipt_t receipt;
	if(vtd_runtime_activation_receipt_read(&receipt) != 0)
		return -EINVAL;
	if(receipt.first_error != 0 || receipt.quarantine_required)
		return -EINVAL;
	if(receipt.unit_count == 0 || receipt.unit_count > 32)
		return -EINVAL;
	uint32_t expected = receipt.unit_count == 32
		? UINT32_MAX
		: (UINT32_C(1) << receipt.unit_count) - 1;
	if(receipt.fault_ready_mask != expected
			|| receipt.final_translation_enabled_mask != expected)
		return -EINVAL;
	for(size_t unit = 0; unit < receipt.unit_count; ++unit)
		if(receipt.fault_epoch[unit] != 1)
			return -EINVAL;
	return 0;
}

static int64_t test_vtd_fault_delivery(void) {
	int64_t ret = test_vtd_deny_all_active();
	if(ret != 0) return ret;
	if(!g_ahci_prepared || !g_ahci_base) {
		printk("vtd-fault: AHCI injector was not prepared\n");
		return -ENODEV;
	}
	vtd_fault_readiness_receipt_t readiness;
	ret = vtd_runtime_fault_readiness_receipt_read(&readiness);
	if(ret != 0 || readiness.unit_count == 0)
		return -EINVAL;
	uint8_t vector = readiness.vectors[0];
	if(readiness.fault_epoch[0] == 0)
		return -EINVAL;
	uint64_t first_epoch = readiness.fault_epoch[0];
	printk("vtd-fault: trigger requester=%04x port=%u vector=%x "
		"epochs=%u epoch=%lu\n",
		(unsigned)g_ahci_requester, (unsigned)g_ahci_port,
		(unsigned)vector, (unsigned)VTD_FAULT_EPOCH_COUNT,
		(unsigned long)first_epoch);

	uint64_t eoi_values[VTD_FAULT_EPOCH_COUNT] = { 0 };
	size_t log_counts[VTD_FAULT_EPOCH_COUNT] = { 0 };
	for(uint32_t epoch = 0; epoch < VTD_FAULT_EPOCH_COUNT; ++epoch) {
		uint64_t eoi_before = 0, eoi_after = 0;
		size_t log_before = 0, log_after = 0;
		uint64_t expected_epoch = first_epoch + epoch;
		ret = run_fault_epoch(&vector, expected_epoch, &eoi_before,
			&eoi_after, &log_before, &log_after);
		if(ret != 0) {
			printk("vtd-fault: epoch %u failed rc=%ld stage=%u\n",
				(unsigned)epoch, (long)ret, (unsigned)epoch);
			dump_fault_diagnostics(vector, 100 + (int)epoch);
			return ret;
		}
		eoi_values[epoch] = eoi_after;
		log_counts[epoch] = log_after;
		printk("vtd-fault: epoch=%u epoch_id=%lu eoi=%lu->%lu "
			"log=%zu->%zu\n",
			(unsigned)epoch, (unsigned long)expected_epoch,
			(unsigned long)eoi_before,
			(unsigned long)eoi_after, log_before, log_after);
		if(epoch > 0 && eoi_values[epoch] <= eoi_values[epoch - 1])
			return -EIO;
		if(epoch > 0 && log_counts[epoch] <= log_counts[epoch - 1])
			return -EIO;
	}

	/* 最终 bounded quiet window：无 late record、EOI 不再变化、无 PPF/PFO。 */
	if(vtd_runtime_fault_runtime_read(0, &g_snapshot) != 0)
		return -EIO;
	size_t final_log_count = g_snapshot.log.count;
	if(g_snapshot.log.current_epoch
			!= first_epoch + VTD_FAULT_EPOCH_COUNT)
		return -EIO;
	uint64_t final_eoi = 0;
	if(intr_eoi_generation(vector, &final_eoi) != 0)
		return -EIO;
	uint64_t started = clocksource_ns();
	while(clocksource_ns() - started < VTD_FAULT_QUIET_WINDOW_NS) {
		uint32_t control = 0;
		uint32_t status = 0;
		uint64_t generation = 0;
		if(read_fault_event_control(&control) != 0
				|| read_fault_status(&status) != 0
				|| intr_eoi_generation(vector, &generation) != 0)
			return -EIO;
		if((control & VTD_FAULT_EVENT_MASKED) != 0
				|| (control & VTD_FAULT_EVENT_PENDING) != 0
				|| !apic_vector_quiescent(vector)
				|| (status & (VTD_FAULT_STATUS_PPF
					| VTD_FAULT_STATUS_PFO)) != 0
				|| generation != final_eoi)
			return -EIO;
		asm volatile("pause");
	}
	if(vtd_runtime_fault_runtime_read(0, &g_snapshot) != 0)
		return -EIO;
	if(g_snapshot.fail_stop || g_snapshot.log.overflowed
			|| g_snapshot.log.count != final_log_count
			|| g_snapshot.log.count
				!= log_counts[VTD_FAULT_EPOCH_COUNT - 1])
		return -EIO;
	return 0;
}

static int wait_fault_consumed(uint8_t vector, uint64_t baseline_eoi,
		size_t baseline_log_count, vtd_fault_runtime_t *runtime) {
	uint64_t deadline = clocksource_ns() + VTD_FAULT_WAIT_NS;
	for(;;) {
		if(vtd_runtime_fault_runtime_read(0, runtime) != 0)
			return -EIO;
		if(runtime->fail_stop || runtime->log.overflowed
				|| runtime->log.count < baseline_log_count)
			return -EIO;
		uint64_t generation = 0;
		if(intr_eoi_generation(vector, &generation) != 0)
			return -EIO;
		uint32_t control = 0;
		if(read_fault_event_control(&control) != 0)
			return -EIO;
		if(generation > baseline_eoi
				&& runtime->log.count > baseline_log_count
				&& apic_vector_quiescent(vector)
				&& (control & VTD_FAULT_EVENT_MASKED) == 0
				&& (control & VTD_FAULT_EVENT_PENDING) == 0)
			return 0;
		if(clocksource_ns() >= deadline)
			return -ETIMEDOUT;
		asm volatile("pause");
	}
}

static int64_t test_vtd_fault_fatal_sink(void) {
	int64_t ret = test_vtd_deny_all_active();
	if(ret != 0) return ret;
	if(!g_ahci_prepared || !g_ahci_base) {
		printk("vtd-fault: AHCI injector was not prepared\n");
		return -ENODEV;
	}
	vtd_fault_readiness_receipt_t readiness;
	ret = vtd_runtime_fault_readiness_receipt_read(&readiness);
	if(ret != 0 || readiness.unit_count == 0)
		return -EINVAL;
	uint8_t vector = readiness.vectors[0];
	/*
	 * 连续注入真实 DMA fault，直到一次 drain 越过 64-slot 软件
	 * fault log 容量：production fault handler 的 append 返回 -ENOSPC，
	 * 必须走 vtd_activation_claim_fatal() 并 panic；若它仍返回，调用方
	 * 会在 fatal-stop oracle 中判失败。
	 */
	printk("vtd-fault: triggering fatal drain sink vector=%x capacity=%u\n",
		(unsigned)vector, (unsigned)VTD_FAULT_LOG_CAPACITY);
	uint64_t started = clocksource_ns();
	for(unsigned attempt = 0; attempt < VTD_FAULT_LOG_CAPACITY + 8; ++attempt) {
		vtd_fault_runtime_t *snapshot = &g_snapshot;
		if(vtd_runtime_fault_runtime_read(0, snapshot) != 0)
			return -EIO;
		if(snapshot->fail_stop || snapshot->log.overflowed
				|| snapshot->log.count > VTD_FAULT_LOG_CAPACITY)
			return -EIO;
		size_t log_before = snapshot->log.count;
		uint64_t eoi_before = 0;
		if(intr_eoi_generation(vector, &eoi_before) != 0)
			return -EINVAL;
		uintptr_t expected_iova = 0;
		ret = trigger_one_epoch(&vector, &expected_iova);
		if(ret != 0) return ret;
		if(log_before == VTD_FAULT_LOG_CAPACITY) {
			printk("vtd-fault: log full but overflow fault returned "
				"without fatal sink\n");
			return -EIO;
		}
		ret = wait_fault_consumed(vector, eoi_before, log_before,
			snapshot);
		if(ret != 0)
			return ret;
		if((attempt % 8U) == 0
				|| snapshot->log.count == VTD_FAULT_LOG_CAPACITY) {
			printk("vtd-fault: sink fill attempt=%u log=%zu elapsed=%lu ms\n",
				attempt, snapshot->log.count,
				(unsigned long)((clocksource_ns() - started)
					/ 1000000ULL));
		}
	}
	return -EIO;
}

static const integration_test_case_t tests[] = {
	{ "vtd_deny_all_active", test_vtd_deny_all_active, 1 },
	{ "vtd_fault_delivery", test_vtd_fault_delivery, 1 },
};

const integration_test_suite_t integration_test_vtd_fault_suite = {
	.name = "vtd_fault", .tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};

static const integration_test_case_t fatal_tests[] = {
	{ "vtd_fault_fatal_sink", test_vtd_fault_fatal_sink, 1 },
};

const integration_test_suite_t integration_test_vtd_fault_fatal_suite = {
	.name = "vtd_fault_fatal", .tests = fatal_tests,
	.test_count = sizeof(fatal_tests) / sizeof(fatal_tests[0]),
};
