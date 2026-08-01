#include <stdint.h>

#include <acpi/acpi.h>

#include "test.h"

static int count_madt_entry(const struct acpi_entry_hdr *entry, void *context) {
	(void)entry;
	(*(int *)context)++;
	return 0;
}

bool acpi_test(void) {
	struct acpi_rsdp rsdp = {
		.signature = { 'R', 'S', 'D', ' ', 'P', 'T', 'R', ' ' },
		.revision = 2,
		.length = sizeof(struct acpi_rsdp),
		.xsdt_addr = 0x1000,
	};
	uint8_t *rsdp_bytes = (uint8_t *)&rsdp;
	uint8_t checksum = 0;
	for(size_t i = 0; i < 20; i++) checksum += rsdp_bytes[i];
	rsdp.checksum = (uint8_t)-checksum;
	checksum = 0;
	for(size_t i = 0; i < sizeof(rsdp); i++) checksum += rsdp_bytes[i];
	rsdp.extended_checksum = (uint8_t)-checksum;
	TEST_CHECK(acpi_validate_rsdp(&rsdp, sizeof(rsdp)) == 0);

	struct acpi_rsdp bad_rsdp = rsdp;
	bad_rsdp.signature[0] = 'X';
	TEST_CHECK(acpi_validate_rsdp(&bad_rsdp, sizeof(bad_rsdp)) == -EINVAL);
	bad_rsdp = rsdp;
	bad_rsdp.checksum++;
	TEST_CHECK(acpi_validate_rsdp(&bad_rsdp, sizeof(bad_rsdp)) == -EINVAL);
	bad_rsdp = rsdp;
	bad_rsdp.extended_checksum++;
	TEST_CHECK(acpi_validate_rsdp(&bad_rsdp, sizeof(bad_rsdp)) == -EINVAL);
	bad_rsdp = rsdp;
	bad_rsdp.length = sizeof(bad_rsdp) - 1;
	TEST_CHECK(acpi_validate_rsdp(&bad_rsdp, sizeof(bad_rsdp)) == -EINVAL);
	bad_rsdp = rsdp;
	bad_rsdp.revision = 1;
	TEST_CHECK(acpi_validate_rsdp(&bad_rsdp, sizeof(bad_rsdp)) == -EINVAL);
	TEST_CHECK(acpi_validate_rsdp(&rsdp, sizeof(rsdp) - 1) == -EINVAL);

	uint64_t storage[16] = {0};
	struct acpi_madt *madt = (struct acpi_madt *)storage;
	struct acpi_entry_hdr *first = madt->entries;
	struct acpi_entry_hdr *second = first + 1;
	first->length = sizeof(*first);
	second->length = sizeof(*second);
	madt->hdr.length = sizeof(*madt) + 2 * sizeof(*first);

	int count = 0;
	TEST_CHECK(acpi_madt_for_each(madt, count_madt_entry, &count) == 0);
	TEST_CHECK(count == 2);

	madt->hdr.length = sizeof(*madt) - 1;
	TEST_CHECK(acpi_madt_for_each(madt, count_madt_entry, &count) == -EINVAL);
	madt->hdr.length = sizeof(*madt) + 1;
	TEST_CHECK(acpi_madt_for_each(madt, count_madt_entry, &count) == -EINVAL);
	madt->hdr.length = sizeof(*madt) + sizeof(*first);
	first->length = 0;
	TEST_CHECK(acpi_madt_for_each(madt, count_madt_entry, &count) == -EINVAL);
	first->length = sizeof(*first) + 1;
	TEST_CHECK(acpi_madt_for_each(madt, count_madt_entry, &count) == -EINVAL);

	TEST_CHECK(acpi_device_sta_enabled(0x0f));
	TEST_CHECK(acpi_device_sta_enabled(0x0b));
	TEST_CHECK(!acpi_device_sta_enabled(0x09));
	TEST_CHECK(!acpi_device_sta_enabled(0x0a));
	uint8_t pci_device;
	uint8_t pci_function;
	TEST_CHECK(acpi_pci_adr_decode(0x001f0007, &pci_device, &pci_function));
	TEST_CHECK(pci_device == 31 && pci_function == 7);
	TEST_CHECK(!acpi_pci_adr_decode(0x00200000, &pci_device, &pci_function));
	TEST_CHECK(!acpi_pci_adr_decode(0x00000008, &pci_device, &pci_function));
	TEST_CHECK(!acpi_pci_adr_decode(1ULL << 32, &pci_device, &pci_function));
	TEST_CHECK(!acpi_pci_adr_decode(0, NULL, &pci_function));
	TEST_CHECK(acpi_pci_adr_context_valid(true, true, true));
	TEST_CHECK(!acpi_pci_adr_context_valid(false, true, true));
	TEST_CHECK(!acpi_pci_adr_context_valid(true, false, true));
	TEST_CHECK(!acpi_pci_adr_context_valid(true, true, false));

	uint8_t topology_storage[sizeof(struct acpi_madt)
		+ 2 * sizeof(struct acpi_madt_ioapic)
		+ 2 * sizeof(struct acpi_madt_interrupt_source_override)] = {0};
	madt = (struct acpi_madt *)topology_storage;
	uint8_t *cursor = (uint8_t *)madt->entries;
	struct acpi_madt_ioapic *io0 = (struct acpi_madt_ioapic *)cursor;
	*io0 = (struct acpi_madt_ioapic) {
		.hdr = { ACPI_MADT_ENTRY_TYPE_IOAPIC, sizeof(*io0) },
		.id = 2,
		.address = 0xfec00000,
		.gsi_base = 0,
	};
	cursor += sizeof(*io0);
	struct acpi_madt_ioapic *io1 = (struct acpi_madt_ioapic *)cursor;
	*io1 = (struct acpi_madt_ioapic) {
		.hdr = { ACPI_MADT_ENTRY_TYPE_IOAPIC, sizeof(*io1) },
		.id = 3,
		.address = 0xfec01000,
		.gsi_base = 24,
	};
	cursor += sizeof(*io1);
	struct acpi_madt_interrupt_source_override *iso0 =
		(struct acpi_madt_interrupt_source_override *)cursor;
	*iso0 = (struct acpi_madt_interrupt_source_override) {
		.hdr = { ACPI_MADT_ENTRY_TYPE_INTERRUPT_SOURCE_OVERRIDE,
			sizeof(*iso0) },
		.source = 0,
		.gsi = 2,
		.flags = ACPI_MADT_POLARITY_CONFORMING
			| ACPI_MADT_TRIGGERING_CONFORMING,
	};
	cursor += sizeof(*iso0);
	struct acpi_madt_interrupt_source_override *iso1 =
		(struct acpi_madt_interrupt_source_override *)cursor;
	*iso1 = (struct acpi_madt_interrupt_source_override) {
		.hdr = { ACPI_MADT_ENTRY_TYPE_INTERRUPT_SOURCE_OVERRIDE,
			sizeof(*iso1) },
		.source = 9,
		.gsi = 25,
		.flags = ACPI_MADT_POLARITY_ACTIVE_LOW
			| ACPI_MADT_TRIGGERING_LEVEL,
	};
	madt->hdr.length = sizeof(topology_storage);

	struct acpi_interrupt_topology topology;
	TEST_CHECK(acpi_madt_parse_interrupt_topology(madt, &topology) == 0);
	TEST_CHECK(topology.ioapic_count == 2);
	TEST_CHECK(topology.override_count == 2);
	TEST_CHECK(topology.ioapics[1].gsi_base == 24);
	TEST_CHECK(topology.overrides[1].gsi == 25);
	uint32_t routed_gsi;
	uint16_t routed_flags;
	TEST_CHECK(acpi_madt_route_isa_irq(&topology, 9,
		&routed_gsi, &routed_flags) == 0);
	TEST_CHECK(routed_gsi == 25);
	TEST_CHECK(routed_flags == (ACPI_MADT_POLARITY_ACTIVE_LOW
		| ACPI_MADT_TRIGGERING_LEVEL));
	TEST_CHECK(acpi_madt_route_isa_irq(&topology, 0,
		&routed_gsi, &routed_flags) == 0);
	TEST_CHECK(routed_gsi == 2);
	TEST_CHECK(routed_flags == (ACPI_MADT_POLARITY_ACTIVE_HIGH
		| ACPI_MADT_TRIGGERING_EDGE));
	TEST_CHECK(acpi_madt_route_isa_irq(&topology, 3,
		&routed_gsi, &routed_flags) == 0);
	TEST_CHECK(routed_gsi == 3 && routed_flags
		== (ACPI_MADT_POLARITY_ACTIVE_HIGH | ACPI_MADT_TRIGGERING_EDGE));
	TEST_CHECK(acpi_madt_route_sci_irq(&topology, 3,
		&routed_gsi, &routed_flags) == 0);
	TEST_CHECK(routed_gsi == 3 && routed_flags
		== (ACPI_MADT_POLARITY_ACTIVE_LOW | ACPI_MADT_TRIGGERING_LEVEL));

	iso1->flags = 2; /* Reserved polarity encoding. */
	TEST_CHECK(acpi_madt_parse_interrupt_topology(madt, &topology) == -EINVAL);
	iso1->flags = ACPI_MADT_POLARITY_ACTIVE_LOW
		| ACPI_MADT_TRIGGERING_LEVEL;
	iso1->source = iso0->source;
	TEST_CHECK(acpi_madt_parse_interrupt_topology(madt, &topology) == -EINVAL);
	iso1->source = 9;
	io1->address = io0->address;
	TEST_CHECK(acpi_madt_parse_interrupt_topology(madt, &topology) == -EINVAL);

	return true;
}
