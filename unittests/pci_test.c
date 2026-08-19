#include <drv/pci.h>

static uint32_t device_bus_detail_calls;
static uint32_t device_firmware_detail_calls;

static void device_bus_detail_probe(const device_t *dev) {
	if(dev) device_bus_detail_calls++;
}

static void device_firmware_detail_probe(const device_t *dev) {
	if(dev) device_firmware_detail_calls++;
}

#include <utils/memutils.h>

#include "test.h"

typedef struct pci_probe_test_state {
	uint16_t command;
	uint32_t bars[6];
	uint32_t size_masks[6];
	uint32_t command_writes;
	uint32_t bar_writes;
	bool sizing[6];
	struct {
		uint16_t offset;
		uint32_t value;
		int width;
	} writes[8];
	uint32_t write_count;
} pci_probe_test_state_t;

static pci_probe_test_state_t pci_probe_state;
static uint32_t pci_probe_test_read(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, int width) {
	(void)segment;
	(void)bus;
	(void)dev;
	(void)func;
	if(offset == PCI_CONFIG_COMMAND && width == 2)
		return pci_probe_state.command;
	if(offset >= PCI_CONFIG_BAR0 && offset < PCI_CONFIG_BAR0 + 24
			&& width == 4) {
		uint8_t index = (offset - PCI_CONFIG_BAR0) / 4;
		return pci_probe_state.sizing[index]
			? pci_probe_state.size_masks[index] : pci_probe_state.bars[index];
	}
	return UINT32_MAX;
}

static void pci_probe_test_write(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, uint32_t value, int width) {
	(void)segment;
	(void)bus;
	(void)dev;
	(void)func;
	if(pci_probe_state.write_count < TEST_ARRAY_SIZE(pci_probe_state.writes)) {
		pci_probe_state.writes[pci_probe_state.write_count].offset = offset;
		pci_probe_state.writes[pci_probe_state.write_count].value = value;
		pci_probe_state.writes[pci_probe_state.write_count].width = width;
		pci_probe_state.write_count++;
	}
	if(offset == PCI_CONFIG_COMMAND && width == 2) {
		pci_probe_state.command = (uint16_t)value;
		pci_probe_state.command_writes++;
		return;
	}
	if(offset >= PCI_CONFIG_BAR0 && offset < PCI_CONFIG_BAR0 + 24
			&& width == 4) {
		uint8_t index = (offset - PCI_CONFIG_BAR0) / 4;
		pci_probe_state.sizing[index] = value == UINT32_MAX;
		if(!pci_probe_state.sizing[index]) pci_probe_state.bars[index] = value;
		pci_probe_state.bar_writes++;
	}
}

bool pci_test(void) {
	uint16_t requester_id = 0;
	TEST_CHECK(pci_requester_id_checked(0, 4, 0, &requester_id)
		&& requester_id == 0x0020);
	TEST_CHECK(pci_requester_id_checked(0, 31, 2, &requester_id)
		&& requester_id == 0x00fa);
	TEST_CHECK(pci_requester_id_checked(255, 31, 7, &requester_id)
		&& requester_id == 0xffff);
	TEST_CHECK(!pci_requester_id_checked(0, 32, 0, &requester_id));
	TEST_CHECK(!pci_requester_id_checked(0, 0, 8, &requester_id));
	TEST_CHECK(!pci_requester_id_checked(0, 0, 0, NULL));
	pci_device_t dev;
	memset(&dev, 0, sizeof(dev));

	dev.header_type = PCI_HEADER_TYPE_NORMAL;
	dev.bars[0] = 0x12345004;
	dev.bars[1] = 0x00000002;
	TEST_CHECK(pci_device_get_bar(&dev, 0)
		== 0x0000000212345004ULL);
	TEST_CHECK(pci_device_bar_is_high_half(&dev, 1));
	TEST_CHECK(pci_device_get_bar(&dev, 1) == 0);
	pci_bar_info_t info;
	TEST_CHECK(!pci_device_probe_bar_info(&dev, 1, &info));
	TEST_CHECK(dev.bar_probed_mask == 0 && dev.bar_valid_mask == 0);

	/* 高半 DWORD 即使位模式像 64-bit low，也不能吞掉后一个独立 BAR。 */
	dev.bars[1] = 0x00000004;
	dev.bars[2] = 0xabcdf000;
	TEST_CHECK(pci_device_bar_is_high_half(&dev, 1));
	TEST_CHECK(!pci_device_bar_is_high_half(&dev, 2));

	/* 64-bit BAR 必须在当前 header 的真实 BAR 范围内有高半。 */
	dev.header_type = PCI_HEADER_TYPE_BRIDGE;
	dev.bars[1] = 0x12345004;
	dev.bars[2] = 0xabcdef01;
	TEST_CHECK(pci_device_get_bar(&dev, 1) == 0);

	dev.header_type = PCI_HEADER_TYPE_CARDBUS;
	dev.bars[0] = 0x12345004;
	TEST_CHECK(pci_device_get_bar(&dev, 0) == 0);

	/* MMIO type bits 11b 是保留编码，不能被当成 64-bit BAR。 */
	dev.header_type = PCI_HEADER_TYPE_NORMAL;
	dev.bars[0] = 0x12345006;
	dev.bars[1] = 0x00000002;
	TEST_CHECK(pci_device_get_bar(&dev, 0) == 0);

	TEST_CHECK(pci_bar_size_from_mask32(0xfffff000U, false) == 0x1000);
	TEST_CHECK(pci_bar_size_from_mask32(0xffffff01U, true) == 0x100);
	TEST_CHECK(pci_bar_size_from_mask32(0, false) == 0);

	memset(&dev, 0, sizeof(dev));
	memset(&pci_probe_state, 0, sizeof(pci_probe_state));
	dev.header_type = PCI_HEADER_TYPE_NORMAL;
	dev.bars[0] = 0x12345004;
	dev.bars[1] = 0x00000002;
	pci_probe_state.command = PCI_COMMAND_IO_SPACE | PCI_COMMAND_MEMORY_SPACE
		| PCI_COMMAND_BUS_MASTER;
	pci_probe_state.bars[0] = dev.bars[0];
	pci_probe_state.bars[1] = dev.bars[1];
	pci_probe_state.size_masks[0] = 0xfffff004;
	pci_probe_state.size_masks[1] = 0xffffffff;
	const pci_probe_test_backend_t backend = {
		.read = pci_probe_test_read,
		.write = pci_probe_test_write,
	};
	pci_probe_set_test_backend(&backend);
	TEST_CHECK(pci_device_probe_bar_info(&dev, 0, &info));
	TEST_CHECK(info.addr == 0x0000000212345000ULL);
	TEST_CHECK(info.size == 0x1000);
	TEST_CHECK(info.flags == PCI_BAR_INFO_64BITS_MMIO);
	TEST_CHECK(pci_probe_state.command
		== (PCI_COMMAND_IO_SPACE | PCI_COMMAND_MEMORY_SPACE
			| PCI_COMMAND_BUS_MASTER));
	TEST_CHECK(pci_probe_state.bars[0] == 0x12345004);
	TEST_CHECK(pci_probe_state.bars[1] == 0x00000002);
	TEST_CHECK(pci_probe_state.command_writes == 2);
	TEST_CHECK(pci_probe_state.bar_writes == 4);
	TEST_CHECK(pci_probe_state.write_count == 6);
	TEST_CHECK(pci_probe_state.writes[0].offset == PCI_CONFIG_COMMAND
		&& pci_probe_state.writes[0].value == 0
		&& pci_probe_state.writes[0].width == 2);
	TEST_CHECK(pci_probe_state.writes[1].offset == PCI_CONFIG_BAR0
		&& pci_probe_state.writes[1].value == UINT32_MAX);
	TEST_CHECK(pci_probe_state.writes[2].offset == PCI_CONFIG_BAR1
		&& pci_probe_state.writes[2].value == UINT32_MAX);
	TEST_CHECK(pci_probe_state.writes[3].offset == PCI_CONFIG_BAR0
		&& pci_probe_state.writes[3].value == 0x12345004);
	TEST_CHECK(pci_probe_state.writes[4].offset == PCI_CONFIG_BAR1
		&& pci_probe_state.writes[4].value == 0x00000002);
	TEST_CHECK(pci_probe_state.writes[5].offset == PCI_CONFIG_COMMAND
		&& pci_probe_state.writes[5].value
			== (PCI_COMMAND_IO_SPACE | PCI_COMMAND_MEMORY_SPACE
				| PCI_COMMAND_BUS_MASTER));
	TEST_CHECK(pci_device_probe_bar_info(&dev, 0, &info));
	TEST_CHECK(pci_probe_state.command_writes == 2);
	TEST_CHECK(pci_probe_state.bar_writes == 4);
	TEST_CHECK(pci_probe_state.write_count == 6);

	memset(&dev, 0, sizeof(dev));
	memset(&pci_probe_state, 0, sizeof(pci_probe_state));
	dev.header_type = PCI_HEADER_TYPE_NORMAL;
	dev.bars[0] = 0x12345000;
	pci_probe_state.command = PCI_COMMAND_MEMORY_SPACE;
	pci_probe_state.bars[0] = dev.bars[0];
	/* An ignored sizing write reads the original BAR, not a valid size mask. */
	pci_probe_state.size_masks[0] = dev.bars[0];
	TEST_CHECK(!pci_device_probe_bar_info(&dev, 0, &info));
	TEST_CHECK(dev.bar_probed_mask == BIT(0) && dev.bar_valid_mask == 0);

	memset(&dev, 0, sizeof(dev));
	memset(&pci_probe_state, 0, sizeof(pci_probe_state));
	dev.header_type = PCI_HEADER_TYPE_NORMAL;
	dev.bars[0] = 0x10000000;
	pci_probe_state.command = PCI_COMMAND_MEMORY_SPACE;
	pci_probe_state.bars[0] = dev.bars[0];
	/* The address mask encodes 4 KiB, but the response incorrectly says I/O. */
	pci_probe_state.size_masks[0] = 0xfffff001;
	TEST_CHECK(!pci_device_probe_bar_info(&dev, 0, &info));
	TEST_CHECK(dev.bar_probed_mask == BIT(0) && dev.bar_valid_mask == 0);
	pci_probe_set_test_backend(NULL);

	device_t child;
	memset(&child, 0, sizeof(child));
	child.name = "child";
	child.dump_bus_details = device_bus_detail_probe;
	child.dump_firmware_details = device_firmware_detail_probe;
	device_bus_detail_calls = 0;
	device_firmware_detail_calls = 0;
	device_test_invoke_dump_details(&child);
	TEST_CHECK(device_bus_detail_calls == 1);
	TEST_CHECK(device_firmware_detail_calls == 1);

	return true;
}
