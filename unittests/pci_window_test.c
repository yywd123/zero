#include <kernel/pci_window.h>

#include <zero/abi.h>

#include <stdio.h>

#include "test.h"

#define PCI_TEST_4K UINT64_C(4096)
#define PCI_TEST_MB UINT64_C(0x100000)
#define PCI_TEST_PHYS0 UINT64_C(0xe0000000)
#define PCI_TEST_PHYS1 UINT64_C(0xf0000000)
#define PCI_TEST_VA UINT64_C(0x0000000040000000)

static bool describe_matches(const pci_window_descriptor_t *descriptor,
		uint16_t segment, uint8_t start_bus, uint8_t end_bus,
		uint64_t length) {
	return descriptor->segment == segment
		&& descriptor->start_bus == start_bus
		&& descriptor->end_bus == end_bus
		&& descriptor->length == length
		&& descriptor->flags == 0;
}

#define CHECK(condition) do { \
	if(!(condition)) { \
		fprintf(stderr, "pci_window_test: failed at line %d\n", __LINE__); \
		return false; \
	} \
} while(0)

bool pci_window_test(void) {
	const pci_window_region_t regions[] = {
		{
			.segment = 0,
			.start_bus = 0,
			.end_bus = 3,
			.physical_start = PCI_TEST_PHYS0,
			.length = 4 * PCI_TEST_MB,
		},
		{
			.segment = 1,
			.start_bus = 0,
			.end_bus = 0,
			.physical_start = PCI_TEST_PHYS1,
			.length = PCI_TEST_MB,
		},
	};
	pci_window_t *window = NULL;
	CHECK(pci_window_create_for_test(regions, 2, &window) == 0 && window);

	pci_window_descriptor_t descriptor = {0};
	CHECK(pci_window_describe(window, 0, &descriptor) == 0
		&& describe_matches(&descriptor, 0, 0, 3, 4 * PCI_TEST_MB));
	CHECK(pci_window_describe(window, 1, &descriptor) == 0
		&& describe_matches(&descriptor, 1, 0, 0, PCI_TEST_MB));
	CHECK(pci_window_describe(window, 2, &descriptor) == -ERANGE);

	CHECK(pci_window_validate_map(window, 0, 0, PCI_TEST_4K, PCI_TEST_VA) == 0);
	CHECK(pci_window_validate_map(window, 0, PCI_TEST_MB, 2 * PCI_TEST_MB,
		PCI_TEST_VA + PCI_TEST_MB) == 0);
	CHECK(pci_window_validate_map(window, 0, PCI_TEST_4K, 0, PCI_TEST_VA)
		== -EINVAL);
	CHECK(pci_window_validate_map(window, 0, 1, PCI_TEST_4K, PCI_TEST_VA)
		== -EINVAL);
	CHECK(pci_window_validate_map(window, 0, 0, PCI_TEST_4K + 1, PCI_TEST_VA)
		== -EINVAL);
	CHECK(pci_window_validate_map(window, 0, 4 * PCI_TEST_MB, PCI_TEST_4K,
		PCI_TEST_VA) == -ERANGE);
	CHECK(pci_window_validate_map(window, 0, 4 * PCI_TEST_MB - PCI_TEST_4K,
		2 * PCI_TEST_4K, PCI_TEST_VA) == -ERANGE);
	CHECK(pci_window_validate_map(window, 1, 0, PCI_TEST_4K, 0) == -EINVAL);
	CHECK(pci_window_validate_map(window, 1, 0, PCI_TEST_4K,
		ZERO_USER_VADDR_MIN - PCI_TEST_4K) == -EINVAL);
	CHECK(pci_window_validate_map(window, 2, 0, PCI_TEST_4K, PCI_TEST_VA)
		== -EINVAL);
	pci_window_put(window);

	pci_window_region_t bad = regions[0];
	bad.length = 3 * PCI_TEST_MB;
	CHECK(pci_window_create_for_test(&bad, 1, &window) == -EINVAL);
	bad = regions[0];
	bad.end_bus = 0;
	CHECK(pci_window_create_for_test(&bad, 1, &window) == -EINVAL);
	bad = regions[0];
	bad.physical_start++;
	CHECK(pci_window_create_for_test(&bad, 1, &window) == -EINVAL);
	pci_window_region_t overlap[2] = {regions[0], regions[0]};
	overlap[1].physical_start = PCI_TEST_PHYS0 + PCI_TEST_MB;
	overlap[1].length = 2 * PCI_TEST_MB;
	overlap[1].end_bus = 1;
	CHECK(pci_window_create_for_test(overlap, 2, &window) == -EINVAL);
	CHECK(pci_window_create_for_test(regions, 0, &window) == -EINVAL);

	return true;
}
