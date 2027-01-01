#include <integration/framework.h>

#include <kernel/log.h>
#include <kernel/paging.h>
#include <kernel/panic.h>
#include <kernel/vtd.h>
#include <kernel/vtd_allowing_domain.h>
#include <kernel/vtd_allowing_runtime.h>
#include <kernel/device_irq_route_msix.h>
#include <kernel/device_irq_route_msix_pci.h>
#include <kernel/apic.h>
#include <kernel/clocksource.h>
#include <kernel/external_vector.h>
#include <kernel/intr.h>

#include <drv/pci.h>

#include <mm/buddy.h>
#include <mm/pmem.h>
#include <mm/vmem.h>

#include <utils/memutils.h>

#define XHCI_DOMAIN_GENERATION UINT64_C(0x58484349)
#define XHCI_DOMAIN_IOVA_BASE UINT64_C(0x100000)
#define XHCI_DOMAIN_ROLE_COUNT 10U

#define XHCI_PCI_VENDOR 0x1b36U
#define XHCI_PCI_DEVICE 0x000dU
#define XHCI_PCI_CLASS 0x0cU
#define XHCI_PCI_SUBCLASS 0x03U
#define XHCI_PCI_PROG_IF 0x30U
#define XHCI_BAR0_BYTES 0x4000U
#define XHCI_BAR0_TYPE_MASK 0x6U
#define XHCI_BAR0_TYPE_64BIT 0x4U
#define XHCI_CAP_MIN_LENGTH 0x20U

typedef struct xhci_probe_state {
	bool prepared;
	uint8_t device;
	uint8_t function;
	uint16_t requester;
	volatile uint8_t *base;
	uint8_t caplength;
	uint16_t hciversion;
	uint16_t max_slots;
	uint16_t max_interrupters;
	uint8_t max_ports;
	uint64_t hccparams1;
	uint32_t dboff;
	uint32_t rtsoff;
} xhci_probe_state_t;

static xhci_probe_state_t g_probe;

static const dma_iova_direction_t g_domain_role_directions[
		XHCI_DOMAIN_ROLE_COUNT] = {
	DMA_IOVA_DIR_TO_DEVICE,    /* command ring */
	DMA_IOVA_DIR_FROM_DEVICE,  /* event ring */
	DMA_IOVA_DIR_TO_DEVICE,    /* ERST */
	DMA_IOVA_DIR_TO_DEVICE,    /* DCBAA */
	DMA_IOVA_DIR_TO_DEVICE,    /* input context */
	DMA_IOVA_DIR_BIDIRECTIONAL,/* output context */
	DMA_IOVA_DIR_TO_DEVICE,    /* EP0 transfer ring */
	DMA_IOVA_DIR_FROM_DEVICE,  /* EP0 data */
	DMA_IOVA_DIR_TO_DEVICE,    /* EP1 IN transfer ring */
	DMA_IOVA_DIR_FROM_DEVICE,  /* EP1 report */
};

static vtd_allowing_domain_pool_t g_domain_pool;
static vtd_allowing_runtime_t g_domain_runtime;
static vtd_allowing_domain_t g_domain;
static page_t *g_domain_pages[XHCI_DOMAIN_ROLE_COUNT];

static inline uint32_t xhci_read32(const volatile uint8_t *base,
		uint32_t offset) {
	return *(const volatile uint32_t *)(base + offset);
}

static int xhci_pci_bar0(uint8_t device, uint8_t function,
		uintptr_t *out_base) {
	if(!out_base) return -EINVAL;
	uint32_t low = pci_read_config_segment(0, 0, device, function,
		PCI_CONFIG_BAR0, 4);
	uint32_t high = pci_read_config_segment(0, 0, device, function,
		PCI_CONFIG_BAR0 + 4U, 4);
	if(low == UINT32_MAX || high == UINT32_MAX) return -EIO;
	if((low & 1U) != 0 || (low & XHCI_BAR0_TYPE_MASK) != XHCI_BAR0_TYPE_64BIT)
		return -ENOTSUP;
	uintptr_t base = (uintptr_t)(low & ~0x0fU)
		| ((uintptr_t)high << 32);
	if(base == 0 || base > UINTPTR_MAX - XHCI_BAR0_BYTES)
		return -EINVAL;
	*out_base = base;
	return 0;
}

int integration_test_xhci_probe_prepare(void) {
	if(g_probe.prepared) return 0;
	unsigned matches = 0;
	uint8_t found_device = 0;
	uint8_t found_function = 0;
	for(uint8_t device = 0; device < 32; ++device) {
		for(uint8_t function = 0; function < 8; ++function) {
			uint32_t id = pci_read_config_segment(0, 0, device,
				function, 0x00, 4);
			if(id == UINT32_MAX || (uint16_t)id == 0xffffU)
				continue;
			if((uint16_t)id != XHCI_PCI_VENDOR
					|| (uint16_t)(id >> 16) != XHCI_PCI_DEVICE)
				continue;
			uint32_t class_register = pci_read_config_segment(0, 0,
				device, function, 0x08, 4);
			if(class_register == UINT32_MAX)
				return -EIO;
			uint8_t class_code = (uint8_t)(class_register >> 24);
			uint8_t subclass = (uint8_t)(class_register >> 16);
			uint8_t prog_if = (uint8_t)(class_register >> 8);
			if(class_code != XHCI_PCI_CLASS
					|| subclass != XHCI_PCI_SUBCLASS
					|| prog_if != XHCI_PCI_PROG_IF)
				continue;
			matches++;
			if(matches > 1) return -EEXIST;
			found_device = device;
			found_function = function;
		}
	}
	if(matches != 1) return -ENODEV;
	uint32_t command_register = pci_read_config_segment(0, 0,
		found_device, found_function, PCI_CONFIG_COMMAND, 2);
	if(command_register == UINT32_MAX
			|| (command_register & 0xffffU) == 0xffffU)
		return -EIO;
	uint16_t command = (uint16_t)command_register;
	command |= PCI_COMMAND_MEMORY_SPACE;
	command &= (uint16_t)~PCI_COMMAND_BUS_MASTER;
	pci_write_config_segment(0, 0, found_device, found_function,
		PCI_CONFIG_COMMAND, command, 2);
	uint32_t command_readback = pci_read_config_segment(0, 0,
		found_device, found_function, PCI_CONFIG_COMMAND, 2);
	if(command_readback == UINT32_MAX
			|| (command_readback & 0xffffU) == 0xffffU
			|| (command_readback & PCI_COMMAND_MEMORY_SPACE) == 0
			|| (command_readback & PCI_COMMAND_BUS_MASTER) != 0)
		return -EIO;

	uintptr_t bar0 = 0;
	int ret = xhci_pci_bar0(found_device, found_function, &bar0);
	if(ret != 0) {
		printk("xhci-probe: BAR0 config failed rc=%d\n", ret);
		return ret;
	}
	uintptr_t uc_base = 0;
	ret = paging_direct_map_set_uc(bar0, XHCI_BAR0_BYTES, &uc_base);
	if(ret != 0) {
		printk("xhci-probe: UC map failed bar0=%lx rc=%d\n",
			(unsigned long)bar0, ret);
		return ret;
	}
	volatile uint8_t *base = (volatile uint8_t *)uc_base;
	uint32_t cap_header = xhci_read32(base, 0x00);
	uint8_t caplength = (uint8_t)(cap_header & 0xffU);
	uint16_t version = (uint16_t)((cap_header >> 16) & 0xffffU);
	uint32_t hcsparams1 = xhci_read32(base, 0x04);
	uint64_t hccparams1 = xhci_read32(base, 0x10);
	uint32_t dboff = xhci_read32(base, 0x14);
	uint32_t rtsoff = xhci_read32(base, 0x18);
	uint16_t max_slots = (uint16_t)(hcsparams1 & 0xffU);
	uint16_t max_interrupters = (uint16_t)((hcsparams1 >> 8) & 0x7ffU);
	uint8_t max_ports = (uint8_t)((hcsparams1 >> 24) & 0xffU);
	printk("xhci-probe: caplength=%x version=%x hcsparams1=%x "
		"hccparams1=%lx dboff=%x rtsoff=%x\n",
		(unsigned)caplength, (unsigned)version,
		(unsigned)hcsparams1, (unsigned long)hccparams1,
		(unsigned)dboff, (unsigned)rtsoff);
	if(caplength < XHCI_CAP_MIN_LENGTH
			|| (uint32_t)caplength + 0x40U > XHCI_BAR0_BYTES
			|| version == 0xffffU || version == 0)
		return -EINVAL;
	if(max_slots == 0 || max_interrupters == 0 || max_ports == 0
			|| dboff == UINT32_MAX || rtsoff == UINT32_MAX
			|| dboff >= XHCI_BAR0_BYTES || rtsoff >= XHCI_BAR0_BYTES
			|| (hccparams1 & UINT64_C(1)) == 0)
		return -EINVAL;
	g_probe = (xhci_probe_state_t) {
		.prepared = true,
		.device = found_device,
		.function = found_function,
		.requester = (uint16_t)(((uint16_t)found_device << 3)
			| found_function),
		.base = base,
		.caplength = caplength,
		.hciversion = version,
		.max_slots = max_slots,
		.max_interrupters = max_interrupters,
		.max_ports = max_ports,
		.hccparams1 = hccparams1,
		.dboff = dboff,
		.rtsoff = rtsoff,
	};
	int enumerated = pci_enumerate_mcfg();
	if(enumerated < 0) return enumerated;
	printk("xhci-probe: pci=00:%02x.%u rid=%04x bar0=%lx caplength=%x "
		"version=%x slots=%u intrs=%u ports=%u dboff=%x rtsoff=%x\n",
		(unsigned)found_device, (unsigned)found_function,
		(unsigned)g_probe.requester,
		(unsigned long)bar0, (unsigned)caplength, (unsigned)version,
		(unsigned)max_slots, (unsigned)max_interrupters,
		(unsigned)max_ports, (unsigned)dboff, (unsigned)rtsoff);
	return 0;
}

static int64_t test_xhci_vtd_requester_audit(void) {
	if(vtd_runtime_state() != VTD_RUNTIME_ACTIVE)
		return -EINVAL;
	vtd_activation_receipt_t receipt;
	if(vtd_runtime_activation_receipt_read(&receipt) != 0
			|| receipt.first_error != 0 || receipt.quarantine_required
			|| receipt.unit_count == 0)
		return -EINVAL;
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(!plan || !plan->rmrr_absent || plan->unit_count != receipt.unit_count
			|| !plan->legacy_mode)
		return -EINVAL;
	vtd_requester_audit_t audit;
	int ret = vtd_requester_audit(0, 0, g_probe.device, g_probe.function,
		&audit);
	if(ret != 0) return ret;
	if(audit.unit_index >= plan->unit_count
			|| audit.requester_id != g_probe.requester
			|| audit.topology_generation != plan->topology_generation)
		return -EINVAL;
	return 0;
}

static int64_t test_xhci_bar0_capability(void) {
	if(!g_probe.prepared || !g_probe.base)
		return -ENODEV;
	uint32_t cap_header = xhci_read32(g_probe.base, 0x00);
	uint16_t version = (uint16_t)((cap_header >> 16) & 0xffffU);
	uint32_t hcsparams1 = xhci_read32(g_probe.base, 0x04);
	uint64_t hccparams1 = xhci_read32(g_probe.base, 0x10);
	uint32_t dboff = xhci_read32(g_probe.base, 0x14);
	uint32_t rtsoff = xhci_read32(g_probe.base, 0x18);
	if((uint8_t)(cap_header & 0xffU) != g_probe.caplength
			|| version != g_probe.hciversion
			|| (uint16_t)(hcsparams1 & 0xffU) != g_probe.max_slots
			|| (uint16_t)((hcsparams1 >> 8) & 0x7ffU)
				!= g_probe.max_interrupters
			|| (uint8_t)((hcsparams1 >> 24) & 0xffU)
				!= g_probe.max_ports
			|| hccparams1 != g_probe.hccparams1
			|| dboff != g_probe.dboff || rtsoff != g_probe.rtsoff)
		return -EIO;
	if(g_probe.caplength + 0x40U > XHCI_BAR0_BYTES)
		return -EINVAL;
	uint32_t usbsts = xhci_read32(g_probe.base,
		g_probe.caplength + 0x04U);
	uint32_t pagesize = xhci_read32(g_probe.base,
		g_probe.caplength + 0x08U);
	if(usbsts == UINT32_MAX || pagesize == UINT32_MAX
			|| pagesize == 0)
		return -EIO;
	uint32_t command_register = pci_read_config_segment(0, 0,
		g_probe.device, g_probe.function, PCI_CONFIG_COMMAND, 2);
	if(command_register == UINT32_MAX
			|| (command_register & 0xffffU) == 0xffffU
			|| (command_register & PCI_COMMAND_BUS_MASTER) != 0)
		return -EIO;
	printk("xhci-probe: usbsts=%x pagesize=%x bus-master=0\n",
		(unsigned)usbsts, (unsigned)pagesize);
	return 0;
}

static int64_t test_xhci_vtd_allowing_attach(void) {
	if(!g_probe.prepared || vtd_runtime_state() != VTD_RUNTIME_ACTIVE)
		return -EINVAL;
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(!plan || !plan->requester_audit_deferred
			|| plan->requester_count != 0)
		return -EINVAL;
	vtd_requester_audit_t audit;
	int ret = vtd_requester_audit(0, 0, g_probe.device, g_probe.function,
		&audit);
	if(ret != 0) return ret;
	if(audit.requester_id != g_probe.requester
			|| audit.topology_generation != plan->topology_generation)
		return -EINVAL;
	uint64_t baseline = buddy_allocated_pages();
	vtd_allowing_backend_t backend;
	ret = vtd_runtime_allowing_runtime_init(&g_domain_runtime, plan,
		audit.unit_index, &backend);
	if(ret != 0) return ret;
	vtd_table_page_allocator_t allocator = vtd_table_page_allocator();
	ret = vtd_allowing_domain_init(&g_domain, &g_domain_pool, plan,
		audit.unit_index, XHCI_DOMAIN_GENERATION, &allocator, &backend);
	if(ret != 0) return ret;
	unsigned mapped = 0;
	unsigned allocated = 0;
	ret = 0;
	for(unsigned i = 0; i < XHCI_DOMAIN_ROLE_COUNT; ++i) {
		page_t *page = buddy_alloc_zone(ZONE_DMA32, 0);
		if(!page) { ret = -ENOMEM; goto cleanup; }
		g_domain_pages[allocated++] = page;
		uintptr_t physical = pmem_paddr_from_page(page);
		if(physical > UINT32_MAX) { ret = -ERANGE; goto cleanup; }
		uint64_t iova = XHCI_DOMAIN_IOVA_BASE
			+ (uint64_t)i * DMA_IOVA_PAGE_SIZE;
		ret = vtd_allowing_domain_map(&g_domain, iova, physical,
			g_domain_role_directions[i], XHCI_DOMAIN_GENERATION);
		if(ret != 0) goto cleanup;
		mapped++;
	}
	ret = vtd_allowing_domain_attach(&g_domain, audit.requester_id,
		&audit, XHCI_DOMAIN_GENERATION);
	if(ret != 0) goto cleanup;
	if(vtd_allowing_domain_state(&g_domain)
			!= VTD_ALLOWING_DOMAIN_ATTACHED
			|| vtd_allowing_domain_requester_count(&g_domain) != 1) {
		ret = -EIO;
		goto cleanup;
	}
	ret = vtd_allowing_domain_allow(&g_domain, XHCI_DOMAIN_GENERATION);
	if(ret != 0) goto cleanup;
	vtd_allowing_domain_receipt_t receipt;
	ret = vtd_allowing_domain_receipt_read(&g_domain, &receipt);
	if(ret != 0 || receipt.first_error != 0
			|| receipt.requester_installed_mask != 1
			|| !receipt.context_invalidated
			|| !receipt.iotlb_invalidated
			|| receipt.cleanup_failed) {
		ret = -EIO;
		goto cleanup;
	}
	if(vtd_allowing_domain_state(&g_domain)
			!= VTD_ALLOWING_DOMAIN_ALLOWING) {
		ret = -EIO;
		goto cleanup;
	}
	printk("xhci-allow: domain=%u unit=%u rid=%04x state=ALLOWING "
		"installed=1 context_invalidated=1 iotlb_invalidated=1 "
		"publish=%u bus-master=0\n",
		(unsigned)g_domain.domain_id, (unsigned)audit.unit_index,
		(unsigned)audit.requester_id, (unsigned)receipt.publish_done);

	ret = vtd_allowing_domain_block(&g_domain, XHCI_DOMAIN_GENERATION);
	if(ret != 0) goto cleanup;
	ret = vtd_allowing_domain_receipt_read(&g_domain, &receipt);
	if(ret != 0 || receipt.first_error != 0
			|| receipt.requester_blocked_mask != 1
			|| !receipt.context_invalidated
			|| !receipt.iotlb_invalidated
			|| vtd_allowing_domain_state(&g_domain)
				!= VTD_ALLOWING_DOMAIN_BLOCKED) {
		ret = -EIO;
		goto cleanup;
	}
	printk("xhci-allow: state=BLOCKED blocked=1 context_invalidated=1 "
		"iotlb_invalidated=1\n");

cleanup:
	if(vtd_allowing_domain_state(&g_domain)
			== VTD_ALLOWING_DOMAIN_ATTACHED
			|| vtd_allowing_domain_state(&g_domain)
				== VTD_ALLOWING_DOMAIN_BLOCKED) {
		if(vtd_allowing_domain_requester_count(&g_domain) == 1
				&& vtd_allowing_domain_detach(&g_domain,
					audit.requester_id,
					XHCI_DOMAIN_GENERATION) != 0
				&& ret == 0)
			ret = -EIO;
	}
	for(unsigned i = mapped; i > 0; --i) {
		uint64_t iova = XHCI_DOMAIN_IOVA_BASE
			+ (uint64_t)(i - 1U) * DMA_IOVA_PAGE_SIZE;
		int unmap_ret = vtd_allowing_domain_unmap(&g_domain, iova,
			XHCI_DOMAIN_GENERATION);
		if(unmap_ret != 0 && ret == 0) ret = unmap_ret;
	}
	if(vtd_allowing_domain_state(&g_domain)
			!= VTD_ALLOWING_DOMAIN_QUARANTINED
			&& vtd_allowing_domain_state(&g_domain)
				!= VTD_ALLOWING_DOMAIN_ALLOWING) {
		int destroy_ret = vtd_allowing_domain_destroy(&g_domain,
			XHCI_DOMAIN_GENERATION);
		if(destroy_ret != 0 && ret == 0) ret = destroy_ret;
	}
	for(unsigned i = 0; i < allocated; ++i) buddy_free(g_domain_pages[i]);
	for(unsigned i = 0; i < XHCI_DOMAIN_ROLE_COUNT; ++i)
		g_domain_pages[i] = NULL;
	if(ret == 0 && buddy_allocated_pages() != baseline) ret = -ENOMEM;
	return ret;
}

static int xhci_msix_read_config(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t *out) {
	(void)context;
	if(!out || !address) return -EINVAL;
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	uint32_t value = pci_read_config_segment(address->segment,
		address->bus, address->device, address->function, offset, width);
	if(width == 1u) value &= 0xffu;
	else if(width == 2u) value &= 0xffffu;
	*out = value;
	return 0;
}

static int xhci_msix_write_config(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t value) {
	(void)context;
	if(!address) return -EINVAL;
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	pci_write_config_segment(address->segment, address->bus,
		address->device, address->function, offset, value, width);
	return 0;
}

static int xhci_msix_read_table(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t *out) {
	(void)context;
	(void)address;
	if(!out || !g_probe.base || offset > XHCI_BAR0_BYTES - 4u
			|| (offset & 3u) != 0)
		return -ERANGE;
	*out = xhci_read32(g_probe.base, offset);
	return 0;
}

static int xhci_msix_write_table(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t value) {
	(void)context;
	(void)address;
	if(!g_probe.base || offset > XHCI_BAR0_BYTES - 4u
			|| (offset & 3u) != 0)
		return -ERANGE;
	*(volatile uint32_t *)(g_probe.base + offset) = value;
	return 0;
}

static int64_t test_xhci_pci_msix_capability(void) {
	if(!g_probe.prepared || !g_probe.base)
		return -ENODEV;
	device_irq_route_msix_pci_address_t address = {
		.segment = 0,
		.bus = 0,
		.device = g_probe.device,
		.function = g_probe.function,
	};
	const device_irq_route_msix_pci_ops_t ops = {
		.read_config = xhci_msix_read_config,
		.write_config = xhci_msix_write_config,
		.read_table = xhci_msix_read_table,
		.write_table = xhci_msix_write_table,
		.context = NULL,
	};
	device_irq_route_msix_pci_cap_t cap;
	int ret = device_irq_route_msix_pci_discover(&ops, &address, 0,
		XHCI_BAR0_BYTES, &cap);
	if(ret != 0) {
		printk("xhci-msix: discover failed rc=%d\n", ret);
		return ret;
	}
	printk("xhci-msix: cap=%x control=%x size=%u bir=%u table=%x "
		"pba_bir=%u pba=%x\n",
		(unsigned)cap.capability_offset,
		(unsigned)cap.message_control, (unsigned)cap.table_size,
		(unsigned)cap.table_bir, (unsigned)cap.table_offset,
		(unsigned)cap.pba_bir, (unsigned)cap.pba_offset);
	uint64_t original_address = 0;
	uint32_t original_data = 0;
	bool original_masked = false;
	ret = device_irq_route_msix_pci_read_entry(&ops, &address, &cap, 0,
		&original_address, &original_data, &original_masked);
	if(ret != 0) {
		printk("xhci-msix: entry0 read failed rc=%d\n", ret);
		return ret;
	}
	printk("xhci-msix: entry0 addr=%lx data=%x masked=%u\n",
		(unsigned long)original_address, (unsigned)original_data,
		(unsigned)original_masked);
	ret = device_irq_route_msix_pci_write_entry(&ops, &address, &cap, 0,
		original_address, original_data, true);
	if(ret != 0) return ret;
	uint64_t address_readback = 0;
	uint32_t data_readback = 0;
	bool masked_readback = false;
	ret = device_irq_route_msix_pci_read_entry(&ops, &address, &cap, 0,
		&address_readback, &data_readback, &masked_readback);
	if(ret != 0) return ret;
	if(address_readback != original_address
			|| data_readback != original_data || !masked_readback)
		return -EIO;
	ret = device_irq_route_msix_pci_write_entry(&ops, &address, &cap, 0,
		original_address, original_data, original_masked);
	if(ret != 0) return ret;
	ret = device_irq_route_msix_pci_read_entry(&ops, &address, &cap, 0,
		&address_readback, &data_readback, &masked_readback);
	if(ret != 0) return ret;
	if(address_readback != original_address
			|| data_readback != original_data
			|| masked_readback != original_masked)
		return -EIO;
	printk("xhci-msix: mask_readback=1 restore=%u\n",
		(unsigned)original_masked);
	return 0;
}

#define XHCI_ROLE_COMMAND 0U
#define XHCI_ROLE_EVENT 1U
#define XHCI_ROLE_ERST 2U
#define XHCI_ROLE_DCBAA 3U
#define XHCI_ROLE_INPUT 4U
#define XHCI_ROLE_OUTPUT 5U
#define XHCI_ROLE_EP0_RING 6U
#define XHCI_ROLE_EP0_DATA 7U
#define XHCI_ROLE_EP1_RING 8U
#define XHCI_ROLE_EP1_REPORT 9U
#define XHCI_OP_USBCMD 0x00U
#define XHCI_OP_USBSTS 0x04U
#define XHCI_OP_CRCR 0x18U
#define XHCI_OP_DCBAAP 0x30U
#define XHCI_OP_CONFIG 0x38U
#define XHCI_RT_INTERRUPTER0 0x20U
#define XHCI_RT_IMAN 0x00U
#define XHCI_RT_IMOD 0x04U
#define XHCI_RT_ERSTSZ 0x08U
#define XHCI_RT_ERSTBA 0x10U
#define XHCI_RT_ERDP 0x18U
#define XHCI_USBCMD_RS 0x00000001U
#define XHCI_USBCMD_HCRST 0x00000002U
#define XHCI_USBCMD_INTE 0x00000004U
#define XHCI_USBSTS_HCH 0x00000001U
#define XHCI_USBSTS_CNR 0x00000800U
#define XHCI_USBSTS_HCE 0x00001000U
#define XHCI_IMAN_IP 0x00000001U
#define XHCI_IMAN_IE 0x00000002U
#define XHCI_ERDP_EHB 0x00000008U
#define XHCI_TRB_CYCLE 0x00000001U
#define XHCI_TRB_TYPE_LINK 6U
#define XHCI_TRB_TYPE_NOOP_COMMAND 23U
#define XHCI_TRB_TYPE_COMMAND_COMPLETION 33U
#define XHCI_TRB_TYPE_SHIFT 10U
#define XHCI_PROBE_TIMEOUT_NS (2ULL * 1000ULL * 1000ULL * 1000ULL)

typedef struct xhci_probe_trb {
	uint32_t parameter_lo;
	uint32_t parameter_hi;
	uint32_t status;
	uint32_t control;
} __attribute__((aligned(16))) xhci_probe_trb_t;

typedef struct xhci_probe_msix_backend {
	const device_irq_route_msix_pci_ops_t *ops;
	device_irq_route_msix_pci_address_t address;
	device_irq_route_msix_pci_cap_t cap;
} xhci_probe_msix_backend_t;

static volatile uint64_t g_xhci_probe_irq_count;

static struct intr_regs_frame *xhci_probe_irq_handler(
		struct intr_regs_frame *frame, void *data) {
	(void)data;
	__atomic_fetch_add(&g_xhci_probe_irq_count, 1, __ATOMIC_RELAXED);
	return frame;
}

static int xhci_probe_msix_write_entry(void *context,
		const device_irq_route_msix_identity_t *identity,
		uint64_t address, uint32_t data, bool masked) {
	xhci_probe_msix_backend_t *backend = context;
	return device_irq_route_msix_pci_write_entry(backend->ops,
		&backend->address, &backend->cap, identity->table_entry,
		address, data, masked);
}

static int xhci_probe_msix_read_entry(void *context,
		const device_irq_route_msix_identity_t *identity,
		uint64_t *address, uint32_t *data, bool *masked) {
	xhci_probe_msix_backend_t *backend = context;
	return device_irq_route_msix_pci_read_entry(backend->ops,
		&backend->address, &backend->cap, identity->table_entry,
		address, data, masked);
}

static int xhci_probe_msix_uninstall(void *context,
		const device_irq_route_msix_identity_t *identity) {
	xhci_probe_msix_backend_t *backend = context;
	uint64_t address = 0;
	uint32_t data = 0;
	bool masked = false;
	int ret = device_irq_route_msix_pci_read_entry(backend->ops,
		&backend->address, &backend->cap, identity->table_entry,
		&address, &data, &masked);
	if(ret != 0) return ret;
	return masked ? 0 : -EIO;
}

static const device_irq_route_msix_backend_t g_xhci_probe_msix_ops = {
	.write_entry = xhci_probe_msix_write_entry,
	.read_entry = xhci_probe_msix_read_entry,
	.uninstall = xhci_probe_msix_uninstall,
};

static inline void xhci_probe_write64(volatile uint8_t *base,
		uint32_t offset, uint64_t value) {
	*(volatile uint64_t *)(base + offset) = value;
}

static inline void xhci_probe_write32(volatile uint8_t *base,
		uint32_t offset, uint32_t value) {
	*(volatile uint32_t *)(base + offset) = value;
}

static bool xhci_probe_deadline_passed(uint64_t started, uint64_t timeout) {
	return clocksource_ns() - started > timeout;
}

static int xhci_probe_wait_status(volatile uint8_t *base,
		uint32_t caplength, uint32_t mask, uint32_t expected) {
	uint64_t started = clocksource_ns();
	for(;;) {
		uint32_t status = xhci_read32(base, caplength + XHCI_OP_USBSTS);
		if((status & mask) == expected) return 0;
		if(xhci_probe_deadline_passed(started, XHCI_PROBE_TIMEOUT_NS))
			return -ETIMEDOUT;
		asm volatile("pause" ::: "memory");
	}
}

static int64_t test_xhci_controller_noop(void) {
	if(!g_probe.prepared || !g_probe.base || g_probe.hccparams1 == 0)
		return -ENODEV;
	if(vtd_runtime_state() != VTD_RUNTIME_ACTIVE)
		return -EINVAL;
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(!plan || !plan->requester_audit_deferred
			|| plan->requester_count != 0)
		return -EINVAL;
	vtd_requester_audit_t audit;
	int ret = vtd_requester_audit(0, 0, g_probe.device, g_probe.function,
		&audit);
	if(ret != 0) return ret;
	if(audit.requester_id != g_probe.requester
			|| audit.topology_generation != plan->topology_generation)
		return -EINVAL;

	uint64_t baseline = buddy_allocated_pages();
	page_t *pages[XHCI_DOMAIN_ROLE_COUNT] = {0};
	uint8_t *cpu[XHCI_DOMAIN_ROLE_COUNT] = {0};
	uint64_t iova[XHCI_DOMAIN_ROLE_COUNT] = {0};
	vtd_allowing_backend_t backend;
	vtd_allowing_domain_t domain = {0};
	bool domain_ready = false;
	unsigned mapped = 0;
	bool route_ready = false;
	bool msix_enabled = false;
	bool handler_installed = false;
	bool bus_master = false;
	bool controller_running = false;
	uint8_t vector = 0;
	bool vector_allocated = false;
	device_irq_route_msix_t route = {0};
	device_irq_route_msix_pci_ops_t msix_ops = {
		.read_config = xhci_msix_read_config,
		.write_config = xhci_msix_write_config,
		.read_table = xhci_msix_read_table,
		.write_table = xhci_msix_write_table,
		.context = NULL,
	};
	device_irq_route_msix_pci_address_t msix_address = {
		.segment = 0,
		.bus = 0,
		.device = g_probe.device,
		.function = g_probe.function,
	};
	device_irq_route_msix_pci_cap_t msix_cap = {0};
	xhci_probe_msix_backend_t msix_backend = {
		.ops = &msix_ops,
		.address = msix_address,
	};

	ret = vtd_runtime_allowing_runtime_init(&g_domain_runtime, plan,
		audit.unit_index, &backend);
	if(ret != 0) goto cleanup;
	vtd_table_page_allocator_t allocator = vtd_table_page_allocator();
	ret = vtd_allowing_domain_init(&domain, &g_domain_pool, plan,
		audit.unit_index, XHCI_DOMAIN_GENERATION, &allocator, &backend);
	if(ret != 0) goto cleanup;
	domain_ready = true;
	for(unsigned i = 0; i < XHCI_DOMAIN_ROLE_COUNT; ++i) {
		page_t *page = buddy_alloc_zone(ZONE_DMA32, 0);
		if(!page) { ret = -ENOMEM; goto cleanup; }
		pages[i] = page;
		cpu[i] = (uint8_t *)vmem_higher_half_from_page(page);
		memset(cpu[i], 0, DMA_IOVA_PAGE_SIZE);
		uintptr_t physical = pmem_paddr_from_page(page);
		if(physical > UINT32_MAX) { ret = -ERANGE; goto cleanup; }
		iova[i] = XHCI_DOMAIN_IOVA_BASE
			+ (uint64_t)i * DMA_IOVA_PAGE_SIZE;
		ret = vtd_allowing_domain_map(&domain, iova[i], physical,
			g_domain_role_directions[i], XHCI_DOMAIN_GENERATION);
		if(ret != 0) goto cleanup;
		mapped++;
	}
	ret = vtd_allowing_domain_attach(&domain, audit.requester_id,
		&audit, XHCI_DOMAIN_GENERATION);
	if(ret != 0) goto cleanup;
	ret = vtd_allowing_domain_allow(&domain, XHCI_DOMAIN_GENERATION);
	if(ret != 0) goto cleanup;

	/* MSI-X route: masked install while domain is allowing, before bus master. */
	ret = device_irq_route_msix_pci_discover(&msix_ops, &msix_address, 0,
		XHCI_BAR0_BYTES, &msix_cap);
	if(ret != 0) goto cleanup;
	if(msix_cap.table_size == 0) { ret = -ENODEV; goto cleanup; }
	msix_backend.cap = msix_cap;
	ret = external_vector_allocate(&vector);
	if(ret != 0) goto cleanup;
	vector_allocated = true;
	vtd_fault_msi_t msi;
	ret = vtd_fault_msi_build(apic_get_self_id(), vector, &msi);
	if(ret != 0) goto cleanup;
	device_irq_route_msix_identity_t identity = {
		.segment = 0,
		.bus = 0,
		.device = g_probe.device,
		.function = g_probe.function,
		.table_entry = 0,
	};
	ret = device_irq_route_msix_acquire(&route, &g_xhci_probe_msix_ops,
		&msix_backend, &identity, vector, msi.address, msi.data,
		XHCI_DOMAIN_GENERATION);
	if(ret != 0) goto cleanup;
	route_ready = true;
	ret = device_irq_route_msix_install_masked(&route);
	if(ret != 0) goto cleanup;
	bool enabled_verified = false;
	ret = device_irq_route_msix_pci_set_enabled(&msix_ops,
		&msix_address, &msix_cap, true, &enabled_verified);
	if(ret != 0 || !enabled_verified) {
		ret = ret != 0 ? ret : -EIO;
		goto cleanup;
	}
	msix_enabled = true;
	ret = intr_register_handler(vector, xhci_probe_irq_handler, NULL);
	if(ret != 0) goto cleanup;
	handler_installed = true;

	uint32_t command = pci_read_config_segment(0, 0, g_probe.device,
		g_probe.function, PCI_CONFIG_COMMAND, 2);
	if(command == UINT32_MAX || (command & 0xffffU) == 0xffffU) {
		ret = -EIO;
		goto cleanup;
	}
	command |= PCI_COMMAND_MEMORY_SPACE | PCI_COMMAND_BUS_MASTER;
	pci_write_config_segment(0, 0, g_probe.device, g_probe.function,
		PCI_CONFIG_COMMAND, command, 2);
	uint32_t command_readback = pci_read_config_segment(0, 0,
		g_probe.device, g_probe.function, PCI_CONFIG_COMMAND, 2);
	if(command_readback == UINT32_MAX
			|| (command_readback & (PCI_COMMAND_MEMORY_SPACE
				| PCI_COMMAND_BUS_MASTER))
				!= (PCI_COMMAND_MEMORY_SPACE
				| PCI_COMMAND_BUS_MASTER)) {
		ret = -EIO;
		goto cleanup;
	}
	bus_master = true;
	ret = device_irq_route_msix_unmask(&route);
	if(ret != 0) goto cleanup;

	uint32_t cap_header = xhci_read32(g_probe.base, 0x00);
	uint32_t hcsparams1 = xhci_read32(g_probe.base, 0x04);
	uint32_t hcsparams2 = xhci_read32(g_probe.base, 0x08);
	uint32_t hccparams1 = xhci_read32(g_probe.base, 0x10);
	uint32_t dboff = xhci_read32(g_probe.base, 0x14);
	uint32_t rtsoff = xhci_read32(g_probe.base, 0x18);
	uint32_t caplength = cap_header & 0xffU;
	uint16_t version = (uint16_t)(cap_header >> 16);
	uint32_t scratch = ((hcsparams2 >> 21) & 0x1fU)
		| (((hcsparams2 >> 27) & 0x1fU) << 5);
	if(caplength < 0x20U || (caplength & 3U) != 0
			|| (version & 0xff00U) != 0x0100U
			|| (hccparams1 & 1U) == 0 || (hccparams1 & 4U) != 0
			|| scratch != 0
			|| (hcsparams1 & 0xffU) == 0
			|| ((hcsparams1 >> 8) & 0x7ffU) == 0
			|| ((hcsparams1 >> 24) & 0xffU) == 0
			|| dboff + 4U > XHCI_BAR0_BYTES
			|| rtsoff + 0x40U > XHCI_BAR0_BYTES) {
		ret = -ENOTSUP;
		goto cleanup;
	}

	/* Reset controller; bounded ready follows profile order. */
	ret = xhci_probe_wait_status(g_probe.base, caplength,
		XHCI_USBSTS_CNR, 0);
	if(ret != 0) goto cleanup;
	command = xhci_read32(g_probe.base, caplength + XHCI_OP_USBCMD);
	uint32_t status = xhci_read32(g_probe.base, caplength + XHCI_OP_USBSTS);
	if((command & XHCI_USBCMD_RS) != 0
			|| (status & XHCI_USBSTS_HCH) == 0) {
		xhci_probe_write32(g_probe.base, caplength + XHCI_OP_USBCMD,
			command & ~(XHCI_USBCMD_RS | XHCI_USBCMD_INTE));
		ret = xhci_probe_wait_status(g_probe.base, caplength,
			XHCI_USBSTS_HCH, XHCI_USBSTS_HCH);
		if(ret != 0) goto cleanup;
	}
	xhci_probe_write32(g_probe.base, caplength + XHCI_OP_USBCMD,
		XHCI_USBCMD_HCRST);
	{
		uint64_t started = clocksource_ns();
		for(;;) {
			uint32_t cmd = xhci_read32(g_probe.base,
				caplength + XHCI_OP_USBCMD);
			uint32_t sts = xhci_read32(g_probe.base,
				caplength + XHCI_OP_USBSTS);
			if((cmd & XHCI_USBCMD_HCRST) == 0
					&& (sts & XHCI_USBSTS_CNR) == 0)
				break;
			if(xhci_probe_deadline_passed(started,
					XHCI_PROBE_TIMEOUT_NS)) {
				ret = -ETIMEDOUT;
				goto cleanup;
			}
			asm volatile("pause" ::: "memory");
		}
	}
	ret = xhci_probe_wait_status(g_probe.base, caplength,
		XHCI_USBSTS_HCH, XHCI_USBSTS_HCH);
	if(ret != 0) goto cleanup;

	volatile xhci_probe_trb_t *command_trbs =
		(volatile xhci_probe_trb_t *)cpu[XHCI_ROLE_COMMAND];
	command_trbs[255] = (xhci_probe_trb_t) {
		.parameter_lo = (uint32_t)iova[XHCI_ROLE_COMMAND],
		.parameter_hi = (uint32_t)(iova[XHCI_ROLE_COMMAND] >> 32),
		.status = 0,
		.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | 2U | 1U,
	};
	uint8_t *erst = cpu[XHCI_ROLE_ERST];
	memcpy(erst, &iova[XHCI_ROLE_EVENT], 8);
	uint32_t segment_size = 256U;
	memcpy(erst + 8, &segment_size, 4);
	xhci_probe_write32(g_probe.base, caplength + XHCI_OP_CONFIG, 1U);
	xhci_probe_write64(g_probe.base, caplength + XHCI_OP_DCBAAP,
		iova[XHCI_ROLE_DCBAA]);
	xhci_probe_write64(g_probe.base, caplength + XHCI_OP_CRCR,
		iova[XHCI_ROLE_COMMAND] | 1U);
	uint32_t rt = rtsoff + XHCI_RT_INTERRUPTER0;
	xhci_probe_write32(g_probe.base, rt + XHCI_RT_ERSTSZ, 1U);
	xhci_probe_write64(g_probe.base, rt + XHCI_RT_ERSTBA,
		iova[XHCI_ROLE_ERST]);
	xhci_probe_write64(g_probe.base, rt + XHCI_RT_ERDP,
		iova[XHCI_ROLE_EVENT] | XHCI_ERDP_EHB);
	xhci_probe_write32(g_probe.base, rt + XHCI_RT_IMOD, 0U);
	xhci_probe_write32(g_probe.base, rt + XHCI_RT_IMAN,
		XHCI_IMAN_IE | XHCI_IMAN_IP);
	asm volatile("mfence" ::: "memory");
	xhci_probe_write32(g_probe.base, caplength + XHCI_OP_USBCMD,
		XHCI_USBCMD_RS | XHCI_USBCMD_INTE);
	{
		uint64_t started = clocksource_ns();
		for(;;) {
			uint32_t sts = xhci_read32(g_probe.base,
				caplength + XHCI_OP_USBSTS);
			if(sts & XHCI_USBSTS_HCE) {
				ret = -EIO;
				goto cleanup;
			}
			if((sts & XHCI_USBSTS_HCH) == 0
					&& (sts & XHCI_USBSTS_CNR) == 0) {
				controller_running = true;
				break;
			}
			if(xhci_probe_deadline_passed(started,
					XHCI_PROBE_TIMEOUT_NS)) {
				ret = -ETIMEDOUT;
				goto cleanup;
			}
			asm volatile("pause" ::: "memory");
		}
	}

	command_trbs[0].parameter_lo = 0;
	command_trbs[0].parameter_hi = 0;
	command_trbs[0].status = 0;
	asm volatile("mfence" ::: "memory");
	command_trbs[0].control = (XHCI_TRB_TYPE_NOOP_COMMAND
		<< XHCI_TRB_TYPE_SHIFT) | XHCI_TRB_CYCLE;
	asm volatile("mfence" ::: "memory");
	xhci_probe_write32(g_probe.base, dboff, 0U);

	volatile xhci_probe_trb_t *event_trbs =
		(volatile xhci_probe_trb_t *)cpu[XHCI_ROLE_EVENT];
	{
		uint64_t started = clocksource_ns();
		for(;;) {
			uint32_t control = __atomic_load_n(
				&event_trbs[0].control, __ATOMIC_ACQUIRE);
			if((control & XHCI_TRB_CYCLE) != 0) break;
			if(xhci_probe_deadline_passed(started,
					XHCI_PROBE_TIMEOUT_NS)) {
				ret = -ETIMEDOUT;
				goto cleanup;
			}
			asm volatile("pause" ::: "memory");
		}
	}
	uint32_t event_control = event_trbs[0].control;
	uint32_t event_status = event_trbs[0].status;
	uint64_t event_parameter = (uint64_t)event_trbs[0].parameter_lo
		| ((uint64_t)event_trbs[0].parameter_hi << 32);
	uint8_t event_type = (uint8_t)((event_control >> XHCI_TRB_TYPE_SHIFT)
		& 0x3fU);
	uint8_t event_code = (uint8_t)(event_status >> 24);
	printk("xhci-noop: event type=%u code=%u trb=%lx irq=%lu\n",
		(unsigned)event_type, (unsigned)event_code,
		(unsigned long)event_parameter,
		(unsigned long)__atomic_load_n(&g_xhci_probe_irq_count,
			__ATOMIC_RELAXED));
	if(event_type != XHCI_TRB_TYPE_COMMAND_COMPLETION
			|| event_code != 1
			|| event_parameter != iova[XHCI_ROLE_COMMAND]) {
		ret = -EIO;
		goto cleanup;
	}
	{
		uint64_t started = clocksource_ns();
		while(__atomic_load_n(&g_xhci_probe_irq_count,
				__ATOMIC_RELAXED) == 0) {
			if(xhci_probe_deadline_passed(started,
					XHCI_PROBE_TIMEOUT_NS)) {
				ret = -ETIMEDOUT;
				goto cleanup;
			}
			asm volatile("pause" ::: "memory");
		}
	}
	printk("xhci-noop: PASS command=%lx event=%lx irq=%lu\n",
		(unsigned long)iova[XHCI_ROLE_COMMAND],
		(unsigned long)event_parameter,
		(unsigned long)__atomic_load_n(&g_xhci_probe_irq_count,
			__ATOMIC_RELAXED));
	/* Consume the event and acknowledge EHB before shutdown. */
	xhci_probe_write64(g_probe.base, rt + XHCI_RT_ERDP,
		(iova[XHCI_ROLE_EVENT] + 16U) | XHCI_ERDP_EHB);
	ret = 0;

cleanup:;
	int first_error = ret;
	bool teardown = true;
	if(route_ready) {
		int mask_ret = device_irq_route_msix_mask(&route);
		if(mask_ret != 0) {
			teardown = false;
			if(first_error == 0) first_error = mask_ret;
		}
	}
	if(teardown) {
		if(handler_installed) {
			uint64_t started = clocksource_ns();
			for(;;) {
				int unregister_ret = irq_unregister(vector,
					xhci_probe_irq_handler, NULL);
				if(unregister_ret == 0) {
					handler_installed = false;
					break;
				}
				if(unregister_ret != -EBUSY
						|| xhci_probe_deadline_passed(started,
							XHCI_PROBE_TIMEOUT_NS)) {
					if(first_error == 0)
						first_error = unregister_ret;
					teardown = false;
					break;
				}
				asm volatile("pause" ::: "memory");
			}
		}
		if(route_ready && teardown) {
			int revoke_ret = device_irq_route_msix_revoke(&route);
			if(revoke_ret != 0) {
				if(first_error == 0) first_error = revoke_ret;
				teardown = false;
			} else {
				route_ready = false;
			}
		}
		if(msix_enabled && teardown) {
			bool disabled_verified = false;
			int disable_ret = device_irq_route_msix_pci_set_enabled(
				&msix_ops, &msix_address, &msix_cap, false,
				&disabled_verified);
			if(disable_ret != 0 || !disabled_verified) {
				if(first_error == 0)
					first_error = disable_ret != 0
						? disable_ret : -EIO;
				teardown = false;
			} else {
				msix_enabled = false;
			}
		}
		if(bus_master && teardown) {
			uint32_t cmd = pci_read_config_segment(0, 0,
				g_probe.device, g_probe.function,
				PCI_CONFIG_COMMAND, 2);
			if(cmd != UINT32_MAX && (cmd & 0xffffU) != 0xffffU) {
				cmd &= ~PCI_COMMAND_BUS_MASTER;
				pci_write_config_segment(0, 0, g_probe.device,
					g_probe.function, PCI_CONFIG_COMMAND, cmd, 2);
				uint32_t readback = pci_read_config_segment(0, 0,
					g_probe.device, g_probe.function,
					PCI_CONFIG_COMMAND, 2);
				if(readback == UINT32_MAX
						|| (readback & 0xffffU) == 0xffffU
						|| (readback & PCI_COMMAND_BUS_MASTER) != 0) {
					if(first_error == 0) first_error = -EIO;
					teardown = false;
				} else {
					bus_master = false;
				}
			} else {
				if(first_error == 0) first_error = -EIO;
				teardown = false;
			}
		}
		if(controller_running && teardown) {
			xhci_probe_write32(g_probe.base,
				caplength + XHCI_OP_USBCMD,
				xhci_read32(g_probe.base, caplength + XHCI_OP_USBCMD)
				& ~(XHCI_USBCMD_RS | XHCI_USBCMD_INTE));
			int stop_ret = xhci_probe_wait_status(g_probe.base,
				caplength, XHCI_USBSTS_HCH, XHCI_USBSTS_HCH);
			if(stop_ret != 0) {
				if(first_error == 0) first_error = stop_ret;
				teardown = false;
			} else {
				controller_running = false;
			}
		}
		if(domain_ready && teardown
				&& vtd_allowing_domain_state(&domain)
					== VTD_ALLOWING_DOMAIN_ALLOWING) {
			int block_ret = vtd_allowing_domain_block(&domain,
				XHCI_DOMAIN_GENERATION);
			if(block_ret != 0) {
				if(first_error == 0) first_error = block_ret;
				teardown = false;
			}
		}
		if(domain_ready && teardown
				&& vtd_allowing_domain_requester_count(&domain) == 1) {
			int detach_ret = vtd_allowing_domain_detach(&domain,
				audit.requester_id, XHCI_DOMAIN_GENERATION);
			if(detach_ret != 0) {
				if(first_error == 0) first_error = detach_ret;
				teardown = false;
			}
		}
		if(domain_ready && teardown) {
			for(unsigned i = mapped; i > 0; --i) {
				int unmap_ret = vtd_allowing_domain_unmap(&domain,
					iova[i - 1U], XHCI_DOMAIN_GENERATION);
				if(unmap_ret != 0) {
					if(first_error == 0) first_error = unmap_ret;
					teardown = false;
					break;
				}
			}
		}
	}
	if(vector_allocated && !handler_installed && teardown) {
		int vec_ret = external_vector_retire(vector);
		if(vec_ret != 0 && first_error == 0) first_error = vec_ret;
		vector_allocated = false;
	}
	if(domain_ready && teardown
			&& vtd_allowing_domain_state(&domain)
				!= VTD_ALLOWING_DOMAIN_QUARANTINED
			&& vtd_allowing_domain_state(&domain)
				!= VTD_ALLOWING_DOMAIN_ALLOWING) {
		int destroy_ret = vtd_allowing_domain_destroy(&domain,
			XHCI_DOMAIN_GENERATION);
		if(destroy_ret != 0 && first_error == 0)
			first_error = destroy_ret;
	}
	if(teardown) {
		for(unsigned i = 0; i < XHCI_DOMAIN_ROLE_COUNT; ++i)
			if(pages[i]) buddy_free(pages[i]);
		if(first_error == 0 && buddy_allocated_pages() != baseline)
			first_error = -ENOMEM;
	}
	return first_error;
}

static const integration_test_case_t tests[] = {
	{ "xhci_vtd_requester_audit", test_xhci_vtd_requester_audit, 1 },
	{ "xhci_bar0_capability_probe", test_xhci_bar0_capability, 1 },
	{ "xhci_vtd_allowing_attach", test_xhci_vtd_allowing_attach, 1 },
	{ "xhci_pci_msix_capability", test_xhci_pci_msix_capability, 1 },
	{ "xhci_controller_noop", test_xhci_controller_noop, 1 },
};

const integration_test_suite_t integration_test_xhci_probe_suite = {
	.name = "xhci_probe", .tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
