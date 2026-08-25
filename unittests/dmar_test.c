#include <acpi/dmar.h>

#include <utils/memutils.h>

#include "arch/x86_64/drv/pci.h"
#include "test.h"

#define TEST_DMAR_HEADER_SIZE 48U

typedef struct dmar_blob {
	uint8_t bytes[2048];
	size_t length;
} dmar_blob_t;

typedef struct dmar_register_fixture {
	uint64_t bases[2];
	uint32_t versions[2];
	uint64_t capabilities[2];
	uint64_t extended_capabilities[2];
	uint32_t global_statuses[2];
	uint32_t calls;
	int fail_call;
} dmar_register_fixture_t;

typedef struct dmar_map_fixture {
	uintptr_t physical[2];
	uint32_t lengths[2];
	uint8_t storage[2][MEM_4K * 2];
	size_t calls;
	int fail_call;
} dmar_map_fixture_t;

static int dmar_fixture_map(void *context, uintptr_t physical_start,
		size_t byte_length, uintptr_t *virtual_start) {
	dmar_map_fixture_t *fixture = context;
	fixture->calls++;
	if(fixture->fail_call > 0
			&& fixture->calls == (size_t)fixture->fail_call)
		return -EIO;
	for(size_t i = 0; i < TEST_ARRAY_SIZE(fixture->physical); ++i) {
		if(fixture->physical[i] != physical_start) continue;
		if(byte_length > sizeof(fixture->storage[i])) return -E2BIG;
		fixture->lengths[i] = byte_length;
		*virtual_start = (uintptr_t)fixture->storage[i];
		return 0;
	}
	return -ENODEV;
}

static int dmar_fixture_read(void *context, uint64_t register_base,
		uint32_t offset, uint8_t width, uint64_t *value) {
	dmar_register_fixture_t *fixture = context;
	fixture->calls++;
	if(fixture->fail_call > 0 && fixture->calls == (uint32_t)fixture->fail_call)
		return -EIO;
	size_t unit;
	for(unit = 0; unit < TEST_ARRAY_SIZE(fixture->bases); unit++)
		if(fixture->bases[unit] == register_base) break;
	if(unit == TEST_ARRAY_SIZE(fixture->bases) || !value) return -ENODEV;
	switch(offset) {
	case 0x00:
		if(width != 4) return -EINVAL;
		*value = fixture->versions[unit];
		return 0;
	case 0x08:
		if(width != 8) return -EINVAL;
		*value = fixture->capabilities[unit];
		return 0;
	case 0x10:
		if(width != 8) return -EINVAL;
		*value = fixture->extended_capabilities[unit];
		return 0;
	case 0x1c:
		if(width != 4) return -EINVAL;
		*value = fixture->global_statuses[unit];
		return 0;
	default:
		return -EINVAL;
	}
}

static void put16(uint8_t *p, uint16_t value) {
	p[0] = value;
	p[1] = value >> 8;
}

static void put32(uint8_t *p, uint32_t value) {
	put16(p, value);
	put16(p + 2, value >> 16);
}

static void put64(uint8_t *p, uint64_t value) {
	put32(p, value);
	put32(p + 4, value >> 32);
}

static void dmar_blob_init(dmar_blob_t *blob) {
	memset(blob, 0, sizeof(*blob));
	memcpy(blob->bytes, "DMAR", 4);
	blob->bytes[8] = 1;
	blob->bytes[36] = 47;
	blob->length = TEST_DMAR_HEADER_SIZE;
}

static size_t dmar_add_scope(dmar_blob_t *blob, uint8_t type,
		uint8_t start_bus, const pci_topology_resolve_step_t *steps,
		size_t step_count) {
	size_t offset = blob->length;
	blob->bytes[offset] = type;
	blob->bytes[offset + 1] = 6 + step_count * 2;
	blob->bytes[offset + 5] = start_bus;
	for(size_t i = 0; i < step_count; i++) {
		blob->bytes[offset + 6 + i * 2] = steps[i].device;
		blob->bytes[offset + 7 + i * 2] = steps[i].function;
	}
	blob->length += 6 + step_count * 2;
	return offset;
}

static size_t dmar_begin_entry(dmar_blob_t *blob, uint16_t type) {
	size_t offset = blob->length;
	put16(blob->bytes + offset, type);
	blob->length += type == 1 ? 24 : 16;
	return offset;
}

static void dmar_end_entry(dmar_blob_t *blob, size_t offset) {
	put16(blob->bytes + offset + 2, blob->length - offset);
}

static size_t dmar_add_drhd(dmar_blob_t *blob, uint8_t flags,
		uint16_t segment, uint64_t base,
		const pci_topology_resolve_step_t *steps, size_t step_count,
		uint8_t scope_type, uint8_t start_bus) {
	size_t offset = dmar_begin_entry(blob, 0);
	blob->bytes[offset + 4] = flags;
	put16(blob->bytes + offset + 6, segment);
	put64(blob->bytes + offset + 8, base);
	if(step_count) dmar_add_scope(blob, scope_type, start_bus, steps, step_count);
	dmar_end_entry(blob, offset);
	return offset;
}

static size_t dmar_add_rmrr(dmar_blob_t *blob, uint16_t segment,
		uint64_t base, uint64_t limit,
		const pci_topology_resolve_step_t *steps, size_t step_count,
		uint8_t scope_type, uint8_t start_bus) {
	size_t offset = dmar_begin_entry(blob, 1);
	put16(blob->bytes + offset + 6, segment);
	put64(blob->bytes + offset + 8, base);
	put64(blob->bytes + offset + 16, limit);
	dmar_add_scope(blob, scope_type, start_bus, steps, step_count);
	dmar_end_entry(blob, offset);
	return offset;
}

static void dmar_finish(dmar_blob_t *blob) {
	put32(blob->bytes + 4, blob->length);
	blob->bytes[9] = 0;
	uint8_t sum = 0;
	for(size_t i = 0; i < blob->length; i++) sum += blob->bytes[i];
	blob->bytes[9] = (uint8_t)-sum;
}

static dmar_scope_t endpoint_scope(uint8_t bus, uint8_t dev, uint8_t func) {
	return (dmar_scope_t) {
		.type = DMAR_SCOPE_PCI_ENDPOINT,
		.start_bus = bus,
		.step_count = 1,
		.steps = {{dev, func}},
	};
}

static dmar_topology_t include_all_topology(uint16_t segment) {
	dmar_topology_t topology = {
		.proof_generation = 1,
		.host_address_width = 47,
		.drhd_count = 1,
		.entry_count = 1,
		.proof_supported = true,
	};
	topology.drhds[0] = (dmar_drhd_t) {
		.segment = segment,
		.register_base = 0xfed90000,
		.include_all = true,
	};
	return topology;
}

static pci_function_fact_t ahci_target(void) {
	return (pci_function_fact_t) {
		.location = {.segment = 0, .bus = 0, .device = 4, .function = 0},
		.generation = 1,
		.incarnation = 1,
		.vendor_id = 0x8086,
		.device_id = 0x2922,
		.class_code = 1,
		.subclass = 6,
		.prog_if = 1,
		.header_type = PCI_HEADER_TYPE_NORMAL,
	};
}

bool dmar_test(void) {
	pci_topology_resolve_step_t endpoint[] = {{4, 0}};
	dmar_blob_t blob;
	dmar_topology_t parsed;
	dmar_blob_init(&blob);
	size_t drhd_offset = dmar_add_drhd(&blob, 0, 0, 0xfed90000,
		endpoint, 1, DMAR_SCOPE_PCI_ENDPOINT, 0);
	dmar_finish(&blob);
	TEST_CHECK(dmar_parse(blob.bytes, blob.length, &parsed) == 0);
	TEST_CHECK(parsed.host_address_width == 48 && parsed.drhd_count == 1
		&& parsed.drhds[0].scope_count == 1
		&& parsed.drhds[0].scopes[0].steps[0].device == 4);
	TEST_CHECK(dmar_parse(blob.bytes, blob.length - 1, &parsed) == -EINVAL);

	dmar_blob_t bad = blob;
	bad.bytes[4] = 47;
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[9]++;
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[36] = 30;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[37] = 0x80;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[38] = 1;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	put16(bad.bytes + drhd_offset + 2, 3);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[drhd_offset + 4] = 2;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[drhd_offset + 5] = 1;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	put64(bad.bytes + drhd_offset + 8, 0xfed90001);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	size_t scope_offset = drhd_offset + 16;
	bad.bytes[scope_offset + 1] = 5;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[scope_offset + 2] = 1;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == 0
		&& !parsed.proof_supported);
	bad = blob;
	bad.bytes[scope_offset + 6] = 32;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad = blob;
	bad.bytes[scope_offset + 7] = 8;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);

	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 1, 0, 0xfed90000, NULL, 0, 0, 0);
	dmar_add_drhd(&bad, 1, 0, 0xfeda0000, NULL, 0, 0, 0);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EEXIST);
	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 0, 0, 0xfed90000, endpoint, 1,
		DMAR_SCOPE_PCI_ENDPOINT, 0);
	dmar_add_drhd(&bad, 0, 1, 0xfed90000, endpoint, 1,
		DMAR_SCOPE_PCI_ENDPOINT, 0);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EEXIST);
	dmar_blob_init(&bad);
	size_t many_scopes = dmar_begin_entry(&bad, 0);
	put64(bad.bytes + many_scopes + 8, 0xfed90000);
	for(size_t i = 0; i <= DMAR_MAX_SCOPES; i++)
		dmar_add_scope(&bad, DMAR_SCOPE_PCI_ENDPOINT, 0, endpoint, 1);
	dmar_end_entry(&bad, many_scopes);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EOVERFLOW);
	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 1, 0, 0xfed90000, NULL, 0, 0, 0);
	for(size_t i = 1; i < DMAR_MAX_ENTRIES; i++) {
		size_t entry = dmar_begin_entry(&bad, 99);
		dmar_end_entry(&bad, entry);
	}
	size_t overflow_entry = dmar_begin_entry(&bad, 99);
	dmar_end_entry(&bad, overflow_entry);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EOVERFLOW);
	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 0, 0, 0xfed90000, endpoint, 1,
		DMAR_SCOPE_PCI_ENDPOINT, 0);
	size_t rmrr_offset = dmar_add_rmrr(&bad, 0, 0x1000, 0x1fff, endpoint, 1,
		DMAR_SCOPE_PCI_ENDPOINT, 0);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == 0);
	bad.bytes[rmrr_offset + 4] = 1;
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	bad.bytes[rmrr_offset + 4] = 0;
	put64(bad.bytes + rmrr_offset + 8, 0x1001);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	put64(bad.bytes + rmrr_offset + 8, 0x2000);
	put64(bad.bytes + rmrr_offset + 16, 0x1fff);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == -EINVAL);
	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 1, 0, 0xfed90000, NULL, 0, 0, 0);
	dmar_add_rmrr(&bad, 0, 0x1000, 0x1fff, endpoint, 1,
		DMAR_SCOPE_IOAPIC, 0);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == 0
		&& !parsed.proof_supported);

	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 0, 0, 0xfed90000, endpoint, 1, 5, 0);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == 0
		&& !parsed.proof_supported);
	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 0, 0, 0xfed90000, endpoint, 1,
		DMAR_SCOPE_IOAPIC, 0);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == 0
		&& parsed.proof_supported);
	dmar_blob_init(&bad);
	dmar_add_drhd(&bad, 1, 0, 0xfed90000, NULL, 0, 0, 0);
	size_t unknown = dmar_begin_entry(&bad, 99);
	dmar_end_entry(&bad, unknown);
	dmar_finish(&bad);
	TEST_CHECK(dmar_parse(bad.bytes, bad.length, &parsed) == 0
		&& !parsed.proof_supported);

	pci_function_fact_t target = ahci_target();
	pci_topology_snapshot_t pci = {
		.functions = {target}, .count = 1, .generation = 1,
	};
	dmar_topology_t topology = include_all_topology(0);
	dmar_requester_proof_t proof;
	topology.proof_generation = 9;
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &target, &proof) == 0);
	TEST_CHECK(proof.requester_id == 0x20 && proof.dmar_generation == 9
		&& proof.function.generation == pci.generation
		&& proof.function.incarnation == target.incarnation
		&& !proof.explicit_scope);
	pci_function_fact_t copied_target = target;
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &copied_target, &proof)
		== 0);
	TEST_CHECK(!pci_topology_has_sibling_function(&pci, &copied_target));
	copied_target.incarnation++;
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &copied_target, &proof)
		== -ESTALE);
	copied_target.incarnation--;
	copied_target.generation++;
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &copied_target, &proof)
		== -ESTALE);
	copied_target.generation--;
	topology.drhd_count = DMAR_MAX_DRHDS + 1;
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &target, &proof)
		== -EINVAL);
	topology.drhd_count = 1;
	topology.drhds[0].scope_count = DMAR_MAX_SCOPES + 1;
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &target, &proof)
		== -EINVAL);
	topology.drhds[0].scope_count = 0;

	topology.drhd_count = 2;
	topology.drhds[1] = (dmar_drhd_t) {
		.segment = 0,
		.register_base = 0xfeda0000,
		.scope_count = 1,
		.scopes = {endpoint_scope(0, 4, 0)},
	};
	topology.proof_generation = 10;
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &target, &proof) == 0
		&& proof.explicit_scope && proof.drhd_register_base == 0xfeda0000);
	topology.drhds[0].include_all = false;
	topology.drhds[0].scope_count = 1;
	topology.drhds[0].scopes[0] = endpoint_scope(0, 4, 0);
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &target, &proof)
		== -EEXIST);
	topology = include_all_topology(1);
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &target, &proof)
		== -ENODEV);
	topology = include_all_topology(0);
	topology.rmrr_count = 1;
	topology.rmrrs[0] = (dmar_rmrr_t) {
		.segment = 0,
		.base = 0x1000,
		.limit = 0x1fff,
		.scope_count = 1,
		.scopes = {endpoint_scope(0, 4, 0)},
	};
	TEST_CHECK(dmar_resolve_requester(&topology, &pci, &target, &proof)
		== -EPERM);

	pci_function_fact_t bridge = {
		.location = {.segment = 0, .bus = 0, .device = 2, .function = 0},
		.generation = 2, .incarnation = 1,
		.header_type = PCI_HEADER_TYPE_BRIDGE,
		.bridge_primary_bus = 0, .bridge_secondary_bus = 1,
		.bridge_subordinate_bus = 1, .bridge_bus_valid = true,
	};
	pci_function_fact_t child = {
		.location = {.segment = 0, .bus = 1, .device = 3, .function = 0},
		.generation = 2, .incarnation = 1,
		.header_type = PCI_HEADER_TYPE_NORMAL,
	};
	child.has_parent_bridge = true;
	child.parent_bridge_location = bridge.location;
	pci_topology_resolve_step_t child_steps[] = {{2, 0}, {3, 0}};
	pci_topology_snapshot_t bridged = {
		.functions = {bridge, child},
		.count = 2,
		.generation = 2,
	};
	bridge.bridge_bus_valid = false;
	TEST_CHECK(pci_topology_is_descendant_of(&bridged, &child, &bridge));
	TEST_CHECK(!pci_topology_is_descendant_of(&bridged, &bridge, &child));
	const pci_function_fact_t *resolved = NULL;
	TEST_CHECK(pci_topology_parent_bridge(&bridged, &child, &resolved) == 0
		&& resolved == &bridged.functions[0]);
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, child_steps, 2, false,
		&resolved) == 0 && resolved == &bridged.functions[1]);
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, child_steps, 0, false,
		&resolved) == -EINVAL);
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, child_steps,
		PCI_TOPOLOGY_MAX_RESOLVE_STEPS + 1, false, &resolved) == -EINVAL);
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, child_steps, 1, true,
		&resolved) == 0 && resolved == &bridged.functions[0]);
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, child_steps, 1, false,
		&resolved) == -ENODEV);
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, child_steps, 2, true,
		&resolved) == -ENODEV);
	pci_topology_resolve_step_t endpoint_then_more[] = {{3, 0}, {0, 0}};
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 1,
		endpoint_then_more, 2, false, &resolved) == -ENODEV);
	pci_topology_resolve_step_t invalid_step[] = {{32, 0}};
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, invalid_step, 1,
		false, &resolved) == -EINVAL);
	bridged.functions[0].bridge_bus_valid = false;
	TEST_CHECK(pci_topology_resolve_by_steps(&bridged, 0, 0, child_steps, 2, false,
		&resolved) == -EINVAL);
	bridged.functions[0].bridge_bus_valid = true;
	bridged.functions[0].bridge_primary_bus = 1;
	TEST_CHECK(pci_topology_validate(&bridged) == -EINVAL);
	bridged.functions[0].bridge_primary_bus = 0;
	bridged.functions[0].bridge_secondary_bus = 0;
	TEST_CHECK(pci_topology_validate(&bridged) == -EINVAL);
	bridged.functions[0].bridge_secondary_bus = 2;
	TEST_CHECK(pci_topology_validate(&bridged) == -EINVAL);
	bridged.functions[0].bridge_secondary_bus = 1;
	bridged.functions[1].location.bus = 2;
	TEST_CHECK(pci_topology_validate(&bridged) == -EINVAL);
	bridged.functions[1].location.bus = 1;
	bridged.functions[1].location.segment = 1;
	TEST_CHECK(pci_topology_validate(&bridged) == -EINVAL);
	bridged.functions[1].location.segment = 0;
	bridged.functions[1].bridge_bus_valid = true;
	TEST_CHECK(pci_topology_validate(&bridged) == -EINVAL);
	bridged.functions[1].bridge_bus_valid = false;
	pci_function_fact_t duplicate_bridge = bridged.functions[0];
	duplicate_bridge.location.device = 4;
	bridged.functions[2] = duplicate_bridge;
	bridged.count = 3;
	TEST_CHECK(pci_topology_validate(&bridged) == -EEXIST);
	bridged.count = 2;
	topology = (dmar_topology_t) {
		.proof_generation = 11, .host_address_width = 47,
		.drhd_count = 1, .entry_count = 1,
		.proof_supported = true,
	};
	topology.drhds[0] = (dmar_drhd_t) {
		.segment = 0, .register_base = 0xfed90000, .scope_count = 1,
		.scopes = {{
			.type = DMAR_SCOPE_PCI_ENDPOINT, .start_bus = 0, .step_count = 2,
			.steps = {{2, 0}, {3, 0}},
		}},
	};
	TEST_CHECK(dmar_resolve_requester(&topology, &bridged, &child, &proof)
		== 0 && proof.requester_id == 0x118 && !proof.direct_root_endpoint);

	topology = include_all_topology(0);
	topology.proof_generation = 12;
	device_discovery_private_binding_t binding;
	TEST_CHECK(dmar_ahci_d2_binding(&topology, &pci, &target, &binding) == 0);
	TEST_CHECK(binding.flags == (DEVICE_DISCOVERY_PRIVATE_PCI_BINDING
		| DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON)
		&& binding.group_member_count == 1 && binding.group_generation == 12
		&& binding.requester_id == 0x20 && binding.reserved8 == 0
		&& binding.reserved32 == 0);
	pci.functions[0].device_id = 0x2923;
	TEST_CHECK(dmar_ahci_d2_binding(&topology, &pci, &target, &binding)
		== -ENODEV);
	pci.functions[0].device_id = 0x2922;
	pci_function_fact_t sibling = target;
	sibling.location.function = 1;
	pci.functions[1] = sibling;
	pci.count = 2;
	TEST_CHECK(dmar_ahci_d2_binding(&topology, &pci, &target, &binding)
		== -ENODEV);
	pci.count = 1;
	pci.functions[0].header_type |= PCI_HEADER_TYPE_MULTIFN;
	TEST_CHECK(dmar_ahci_d2_binding(&topology, &pci, &target, &binding)
		== -ENODEV);
	pci.functions[0].header_type = PCI_HEADER_TYPE_NORMAL;
	pci.functions[0].device_id = 0x2923;
	TEST_CHECK(dmar_ahci_d2_binding(&topology, &pci, &target, &binding)
		== -ENODEV);
	pci.functions[0].device_id = 0x2922;
	target.location.segment = 1;
	TEST_CHECK(dmar_ahci_d2_binding(&topology, &pci, &target, &binding)
		== -ESTALE);

	topology = include_all_topology(0);
	topology.proof_generation = 13;
	topology.drhd_count = 2;
	topology.drhds[1] = (dmar_drhd_t) {
		.segment = 1,
		.register_base = 0xfeda0000,
		.include_all = true,
	};
	dmar_register_fixture_t registers = {
		.bases = {0xfed90000, 0xfeda0000},
		.versions = {0x10, 0x21},
		.capabilities = {UINT64_C(0x1122334455667788),
			UINT64_C(0x8877665544332211)},
		.extended_capabilities = {UINT64_C(0xaabbccddeeff0011),
			UINT64_C(0x1100ffeeddccbbaa)},
	};
	dmar_capability_snapshot_t capabilities;
	memset(&capabilities, 0xa5, sizeof(capabilities));
	TEST_CHECK(dmar_discover_capabilities(&topology, dmar_fixture_read,
		&registers, &capabilities) == 0);
	TEST_CHECK(registers.calls == 8 && capabilities.topology_generation == 13
		&& capabilities.drhd_count == 2
		&& capabilities.drhds[0].segment == 0
		&& capabilities.drhds[0].version == 0x10
		&& capabilities.drhds[0].capability
			== UINT64_C(0x1122334455667788)
		&& capabilities.drhds[0].extended_capability
			== UINT64_C(0xaabbccddeeff0011)
		&& capabilities.drhds[1].segment == 1
		&& capabilities.drhds[1].register_base == 0xfeda0000
		&& capabilities.drhds[1].version == 0x21);
	dmar_map_fixture_t map_fixture = {
		.physical = {0xfed90000, 0xfeda0000},
	};
	uint32_t window_lengths[] = {MEM_4K, MEM_4K * 2};
	dmar_register_windows_t windows;
	memset(&windows, 0xa5, sizeof(windows));
	TEST_CHECK(dmar_map_register_windows(&topology, window_lengths,
		dmar_fixture_map, &map_fixture, &windows) == 0);
	TEST_CHECK(map_fixture.calls == 2 && windows.count == 2
		&& windows.units[0].physical_start == 0xfed90000
		&& windows.units[0].byte_length == MEM_4K
		&& windows.units[1].physical_start == 0xfeda0000
		&& windows.units[1].byte_length == MEM_4K * 2);
	uint32_t test_value = UINT32_C(0x12345678);
	memcpy(map_fixture.storage[1] + MEM_4K, &test_value, sizeof(test_value));
	uint64_t read_value;
	TEST_CHECK(dmar_read_register_windows(&windows, 0xfeda0000, MEM_4K, 4,
		&read_value) == 0 && read_value == test_value);
	TEST_CHECK(dmar_read_register_windows(&windows, 0xfed90000, MEM_4K, 4,
		&read_value) == -ERANGE);
	dmar_register_windows_t unchanged_windows;
	memset(&unchanged_windows, 0x5a, sizeof(unchanged_windows));
	dmar_register_windows_t expected_windows = unchanged_windows;
	map_fixture.calls = 0;
	map_fixture.fail_call = 2;
	TEST_CHECK(dmar_map_register_windows(&topology, window_lengths,
		dmar_fixture_map, &map_fixture, &unchanged_windows) == -EIO
		&& memcmp(&unchanged_windows, &expected_windows,
			sizeof(unchanged_windows)) == 0);

	dmar_capability_snapshot_t unchanged;
	memset(&unchanged, 0x5a, sizeof(unchanged));
	dmar_capability_snapshot_t expected = unchanged;
	registers.calls = 0;
	registers.fail_call = 6;
	TEST_CHECK(dmar_discover_capabilities(&topology, dmar_fixture_read,
		&registers, &unchanged) == -EIO
		&& memcmp(&unchanged, &expected, sizeof(unchanged)) == 0);
	registers.calls = 0;
	registers.fail_call = 0;
	registers.global_statuses[1] = BIT(31);
	TEST_CHECK(dmar_discover_capabilities(&topology, dmar_fixture_read,
		&registers, &unchanged) == -EBUSY
		&& registers.calls == 8
		&& memcmp(&unchanged, &expected, sizeof(unchanged)) == 0);
	topology.drhd_count = 0;
	TEST_CHECK(dmar_discover_capabilities(&topology, dmar_fixture_read,
		&registers, &unchanged) == -EINVAL);
	topology.drhd_count = 1;
	topology.proof_supported = false;
	TEST_CHECK(dmar_discover_capabilities(&topology, dmar_fixture_read,
		&registers, &unchanged) == -EINVAL);

	pci_function_fact_t duplicate = target;
	pci = (pci_topology_snapshot_t) {
		.functions = {target, duplicate}, .count = 2, .generation = 1,
	};
	TEST_CHECK(pci_topology_validate(&pci) == -EEXIST);
	pci.functions[1].location.function = 1;
	pci.functions[1].generation = 2;
	TEST_CHECK(pci_topology_validate(&pci) == -EINVAL);
	pci.functions[1].generation = 1;
	pci.functions[1].has_parent_bridge = true;
	pci.functions[1].parent_bridge_location = bridge.location;
	TEST_CHECK(pci_topology_validate(&pci) == -EINVAL);
	bridge.generation = 1;
	bridge.has_parent_bridge = true;
	bridge.parent_bridge_location = pci.functions[1].location;
	pci.functions[1].header_type = PCI_HEADER_TYPE_BRIDGE;
	pci.functions[1].bridge_bus_valid = true;
	pci.functions[1].bridge_primary_bus = pci.functions[1].location.bus;
	pci.functions[1].bridge_secondary_bus = 2;
	pci.functions[1].bridge_subordinate_bus = 2;
	pci.functions[0] = bridge;
	TEST_CHECK(pci_topology_validate(&pci) == -EINVAL);
	return true;
}
