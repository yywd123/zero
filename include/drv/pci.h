#pragma once

#include <kernel/driver.h>

#define PCI_VENDOR_INVALID 0xffff

#define PCI_CONFIG_VENDOR 0x00
#define PCI_CONFIG_DEVICE 0x02
#define PCI_CONFIG_COMMAND 0x04
#define PCI_CONFIG_STATUS 0x06
#define PCI_CONFIG_REVISION 0x08
#define PCI_CONFIG_PROG_IF 0x09
#define PCI_CONFIG_SUBCLASS 0x0a
#define PCI_CONFIG_CLASS 0x0b
#define PCI_CONFIG_CACHE_LN 0x0c
#define PCI_CONFIG_LATENCY 0x0d
#define PCI_CONFIG_HEADER_TYPE 0x0e
#define PCI_CONFIG_BIST 0x0f
#define PCI_CONFIG_BAR0 0x10
#define PCI_CONFIG_BAR1 0x14
#define PCI_CONFIG_BAR2 0x18
#define PCI_CONFIG_BAR3 0x1c
#define PCI_CONFIG_BAR4 0x20
#define PCI_CONFIG_BAR5 0x24
#define PCI_CONFIG_PRIMARY_BUS 0x18
#define PCI_CONFIG_SEC_BUS 0x19
#define PCI_CONFIG_SUBORDINATE_BUS 0x1a
#define PCI_CONFIG_CAP_PTR 0x34
#define PCI_CONFIG_INTR_LINE 0x3c
#define PCI_CONFIG_INTR_PIN 0x3d

#define PCI_COMMAND_IO_SPACE BIT(0)
#define PCI_COMMAND_MEMORY_SPACE BIT(1)
#define PCI_COMMAND_BUS_MASTER BIT(2)

#define PCI_HEADER_TYPE_NORMAL 0x00
#define PCI_HEADER_TYPE_BRIDGE 0x01
#define PCI_HEADER_TYPE_CARDBUS 0x02
#define PCI_HEADER_TYPE_MULTIFN BIT(7)

#define PCI_HEADER_TYPE(header_type) ((header_type) & 0x7f)
#define PCI_HEADER_TYPE_IS_MULTIFN(header_type)                                \
	(!!((header_type) & PCI_HEADER_TYPE_MULTIFN))

#define PCI_CLASS_BRIDGE_HOST 0x0600
#define PCI_CLASS_BRIDGE_PCI 0x0604

extern bus_t g_pci_bus;

typedef struct pci_bar_info {
	uintptr_t addr;
	uintptr_t size;
	uint32_t flags;
} pci_bar_info_t;

typedef struct pci_device {
	device_t meta;
	uint16_t segment;
	uint8_t bus;
	uint8_t dev;
	uint8_t func;
	uint16_t vendor_id;
	uint16_t device_id;
	uint8_t revision;
	uint8_t prog_if;
	uint8_t class_code;
	uint8_t subclass;
	uint8_t header_type;
	uint32_t bars[6];
	pci_bar_info_t bar_info[6];
	uint8_t bar_probed_mask;
	uint8_t bar_valid_mask;
	uint8_t irq_line;
	uint8_t irq_pin;
	uint8_t bridge_primary_bus;
	uint8_t bridge_secondary_bus;
	uint8_t bridge_subordinate_bus;
	bool bridge_bus_valid;
} pci_device_t;

bool pci_requester_id_checked(uint8_t bus, uint8_t dev, uint8_t func,
	uint16_t *out_requester_id);

typedef struct {
	uint32_t vendor;
	uint32_t device;
	uint32_t subvendor;
	uint32_t subdevice;
	uint32_t class;
	uint32_t class_mask;
} pci_device_id_t;

#define PCI_BAR_IS_IO(bar) ((bar) & BIT(0))
#define PCI_BAR_MMIO_TYPE_MASK (BIT(2) | BIT(1))
#define PCI_BAR_MMIO_TYPE_64BIT BIT(2)
#define PCI_BAR_MMIO_TYPE_RESERVED (BIT(2) | BIT(1))
#define PCI_BAR_MMIO_IS_64BIT(bar) \
	(((bar) & PCI_BAR_MMIO_TYPE_MASK) == PCI_BAR_MMIO_TYPE_64BIT)
#define PCI_BAR_MMIO_TYPE_VALID(bar) \
	(((bar) & PCI_BAR_MMIO_TYPE_MASK) != PCI_BAR_MMIO_TYPE_RESERVED)

#define PCI_BAR_IO_ADDRESS(bar) ((uintptr_t)(bar) & ~0x3ull)
#define PCI_BAR_MMIO_ADDRESS(bar) ((uintptr_t)(bar) & ~0xfull)

static inline uintptr_t pci_bar_size_from_mask32(uint32_t mask, bool is_io) {
	uint32_t address_mask = is_io ? ~0x3U : ~0xfU;
	uint32_t size_mask = mask & address_mask;
	return size_mask ? (uint32_t)(~size_mask + 1U) : 0;
}

#define PCI_BAR_INFO_IO BIT(0)
#define PCI_BAR_INFO_64BITS_MMIO BIT(1)

uintptr_t pci_device_get_bar(pci_device_t *dev, uint8_t idx);
bool pci_device_bar_is_high_half(const pci_device_t *dev, uint8_t idx);
/*
 * The first call for a BAR temporarily disables decode and bus mastering,
 * writes all ones to size the BAR, restores hardware state, and caches the
 * result. Later calls only read the cached result.
 */
bool pci_device_probe_bar_info(pci_device_t *dev, uint8_t idx,
	pci_bar_info_t *out);

#ifdef ZERO_HOST_TEST
typedef struct pci_probe_test_backend {
	uint32_t (*read)(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, int width);
	void (*write)(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, uint32_t value, int width);
} pci_probe_test_backend_t;
void pci_probe_set_test_backend(const pci_probe_test_backend_t *backend);
#endif

uint32_t pci_read_config(
		uint8_t bus, uint8_t dev, uint8_t func, uint16_t offset, int width);
uint32_t pci_read_config_segment(uint16_t segment, uint8_t bus, uint8_t dev,
	uint8_t func, uint16_t offset, int width);
void pci_write_config(uint8_t bus,
											uint8_t dev,
											uint8_t func,
											uint16_t offset,
											uint32_t val,
											int width);
void pci_write_config_segment(uint16_t segment, uint8_t bus, uint8_t dev,
	uint8_t func, uint16_t offset, uint32_t val, int width);
bool pci_config_available(uint16_t segment, uint8_t bus);
size_t pci_config_space_size(uint16_t segment, uint8_t bus);

void pci_bus_init(void);
void pci_print_device(pci_device_t *dev);

int pci_enumerate_bus(device_t *parent, uint16_t segment, uint8_t bus);
pci_device_t *pci_find_device(uint16_t segment, uint8_t bus, uint8_t dev,
	uint8_t func);

/* Initialize architecture PCI config-space access before enumeration. */
void pci_config_access_init_arch(void);

#include_next <drv/pci.h>
