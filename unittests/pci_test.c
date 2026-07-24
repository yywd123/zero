#include <drv/pci.h>

#include <utils/memutils.h>

#include "test.h"

bool pci_test(void) {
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
	TEST_CHECK(!pci_device_get_bar_info(&dev, 1, &info));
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

	return true;
}
