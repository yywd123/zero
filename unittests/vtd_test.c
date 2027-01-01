#include <kernel/vtd.h>

#include <kernel/cache.h>
#include <utils/memutils.h>

#include "test.h"

static uintptr_t table_page_next;
static int table_page_allocated;
static int table_page_freed;

static int table_page_fail_after = -1;
static int table_writeback_count;
static int table_writeback_fail_after = -1;
static uint8_t activation_events[DMAR_MAX_DRHDS * 7];
static size_t activation_event_count;
static int activation_fail_event = -1;
static uint16_t fault_present_mask;
static int fault_ack_count;
static int fault_ack_fail_after = -1;
static uint32_t fault_status_value;
static uint32_t fault_status_after_ack;
static int fault_status_read_fail;
static int fault_clear_overflow_fail;
static size_t fault_read_order[8];
static size_t fault_read_order_count;
static uint32_t legacy_fault_status;
static uint32_t register_offsets[16];
static uint64_t register_values[16];
static size_t register_event_count;
static uint64_t legacy_fault_low[8];
static uint64_t legacy_fault_high[8];
static uint32_t register32_offsets[64];
static uint32_t register32_values[64];
static size_t register32_event_count;
static uint32_t fault_event_control;
static uint32_t fault_event_upper_address;
static uint32_t fault_event_address;
static uint32_t fault_event_data;
static uint16_t preflight_pci_commands[PCI_TOPOLOGY_MAX_FUNCTIONS];
static uint32_t preflight_status[DMAR_MAX_DRHDS];
static uint64_t preflight_context_command[DMAR_MAX_DRHDS];
static uint64_t preflight_iotlb_command[DMAR_MAX_DRHDS];
static vtd_activation_authority_t *activation_authority;

static int preflight_pci_read(void *private, uint16_t segment, uint8_t bus,
		uint8_t device, uint8_t function, uint16_t *command) {
	const vtd_activation_plan_t *plan = private;
	for(size_t i = 0; i < plan->requester_count; ++i) {
		const vtd_requester_plan_t *requester = &plan->requesters[i];
		if(requester->function.location.segment == segment
				&& requester->function.location.bus == bus
				&& requester->function.location.device == device
				&& requester->function.location.function == function) {
			*command = preflight_pci_commands[i];
			return 0;
		}
	}
	return -ENODEV;
}

static int preflight_read32(void *private, size_t unit, uint32_t offset,
		uint32_t *value) {
	(void)private;
	if(offset != VTD_REGISTER_GLOBAL_STATUS_OFFSET) return -EINVAL;
	*value = preflight_status[unit];
	return 0;
}

static int preflight_read64(void *private, size_t unit, uint32_t offset,
		uint64_t *value) {
	const vtd_activation_plan_t *plan = private;
	if(offset == VTD_REGISTER_CONTEXT_COMMAND_OFFSET)
		*value = preflight_context_command[unit];
	else if(offset == plan->units[unit].iotlb_register_offset + 8U)
		*value = preflight_iotlb_command[unit];
	else return -EINVAL;
	return 0;
}

static int register_read32(void *private, size_t unit, uint32_t offset,
	uint32_t *value) {
	(void)private;
	(void)unit;
	if(register32_event_count < TEST_ARRAY_SIZE(register32_offsets)) {
		register32_offsets[register32_event_count] = offset;
		register32_values[register32_event_count] = UINT32_MAX;
		register32_event_count++;
	}
	if(offset == VTD_FAULT_EVENT_CONTROL_OFFSET)
		*value = fault_event_control;
	else if(offset == VTD_FAULT_EVENT_UPPER_ADDRESS_OFFSET)
		*value = fault_event_upper_address;
	else if(offset == VTD_FAULT_EVENT_ADDRESS_OFFSET)
		*value = fault_event_address;
	else if(offset == VTD_FAULT_EVENT_DATA_OFFSET)
		*value = fault_event_data;
	else if(offset == VTD_REGISTER_FAULT_STATUS_OFFSET)
		*value = legacy_fault_status;
	else return -EINVAL;
	return 0;
}

static int register_write32(void *private, size_t unit, uint32_t offset,
	uint32_t value) {
	(void)private;
	(void)unit;
	if(register32_event_count < TEST_ARRAY_SIZE(register32_offsets)) {
		register32_offsets[register32_event_count] = offset;
		register32_values[register32_event_count] = value;
		register32_event_count++;
	}
	if(offset == VTD_FAULT_EVENT_CONTROL_OFFSET) fault_event_control = value;
	else if(offset == VTD_REGISTER_FAULT_STATUS_OFFSET
			&& value == VTD_FAULT_STATUS_PFO)
		legacy_fault_status &= ~VTD_FAULT_STATUS_PFO;
	return 0;
}
static uint8_t readiness_events[64];
static size_t readiness_event_count;
static int readiness_fail_event = -1;
static uint64_t readiness_epoch_values[DMAR_MAX_DRHDS];

static int readiness_event(uint8_t phase, size_t unit) {
	if(readiness_fail_event >= 0
			&& readiness_event_count == (size_t)readiness_fail_event) {
		readiness_fail_event = -1;
		return -EIO;
	}
	readiness_events[readiness_event_count++] = phase * 8 + unit;
	return 0;
}

static int readiness_mask(void *private, size_t unit) {
	(void)private;
	return readiness_event(0, unit);
}

static int readiness_allocate(void *private, size_t unit, uint8_t *vector) {
	(void)private;
	int ret = readiness_event(1, unit);
	if(ret == 0) *vector = 0x40 + (uint8_t)unit;
	return ret;
}

static int readiness_register(void *private, size_t unit, uint8_t vector) {
	(void)private;
	if(vector != 0x40 + unit) return -EINVAL;
	return readiness_event(2, unit);
}

static int readiness_program(void *private, size_t unit, uint8_t vector) {
	(void)private;
	if(vector != 0x40 + unit) return -EINVAL;
	return readiness_event(3, unit);
}

static int readiness_drain(void *private, size_t unit) {
	(void)private;
	return readiness_event(4, unit);
}

static int readiness_unmask(void *private, size_t unit) {
	(void)private;
	return readiness_event(5, unit);
}

static int readiness_wait_quiet(void *private, size_t unit, uint8_t vector) {
	(void)private;
	if(vector != 0x40 + unit) return -EINVAL;
	return readiness_event(6, unit);
}

static int readiness_read_epoch(void *private, size_t unit, uint64_t *epoch) {
	(void)private;
	if(unit >= DMAR_MAX_DRHDS || !epoch) return -EINVAL;
	*epoch = readiness_epoch_values[unit];
	return 0;
}

static int readiness_post_drain(void *private, size_t unit) {
	(void)private;
	return readiness_event(9, unit);
}

static int readiness_unregister(void *private, size_t unit, uint8_t vector) {
	(void)private;
	if(vector != 0x40 + unit) return -EINVAL;
	return readiness_event(6, unit);
}

static int readiness_cancel(void *private, size_t unit, uint8_t vector) {
	(void)private;
	if(vector != 0x40 + unit) return -EINVAL;
	return readiness_event(7, unit);
}

static int readiness_retire(void *private, size_t unit, uint8_t vector) {
	(void)private;
	if(vector != 0x40 + unit) return -EINVAL;
	return readiness_event(8, unit);
}

static int register_read64(void *private, size_t unit, uint32_t offset,
	uint64_t *value) {
	const vtd_activation_plan_t *plan = private;
	uint32_t base = plan->units[unit].fault_record_offset;
	if(offset < base || ((offset - base) & 7U)) return -EINVAL;
	size_t record = (offset - base) / 16U;
	if(record >= plan->units[unit].fault_record_count) return -ERANGE;
	register_offsets[register_event_count] = offset;
	register_values[register_event_count++] = UINT64_MAX;
	*value = ((offset - base) & 8U)
		? legacy_fault_high[record] : legacy_fault_low[record];
	return 0;
}

static int register_write64(void *private, size_t unit, uint32_t offset,
	uint64_t value) {
	const vtd_activation_plan_t *plan = private;
	uint32_t base = plan->units[unit].fault_record_offset;
	if(offset < base || ((offset - base) & 15U) != 8U) return -EINVAL;
	register_offsets[register_event_count] = offset;
	register_values[register_event_count++] = value;
	if(offset >= plan->units[unit].fault_record_offset + 8
			&& value == VTD_LEGACY_FAULT_RECORD_VALID) {
		size_t record = (offset - plan->units[unit].fault_record_offset - 8) / 16;
		if(record < TEST_ARRAY_SIZE(legacy_fault_high))
			legacy_fault_high[record] &= ~VTD_LEGACY_FAULT_RECORD_VALID;
	}
	return 0;
}

static int fault_read_status(void *private, size_t unit, uint32_t *status) {
	(void)private;
	(void)unit;
	if(fault_status_read_fail) return -EIO;
	*status = fault_status_value;
	return 0;
}

static int fault_clear_overflow(void *private, size_t unit) {
	(void)private;
	(void)unit;
	if(fault_clear_overflow_fail) return -EIO;
	fault_status_value &= ~VTD_FAULT_STATUS_PFO;
	return 0;
}

static int fault_read_record(void *private, size_t unit, size_t record,
		bool *present, uint64_t *raw_low, uint64_t *raw_high) {
	(void)private;
	if(fault_read_order_count < TEST_ARRAY_SIZE(fault_read_order))
		fault_read_order[fault_read_order_count++] = record;
	*present = (fault_present_mask & BIT(record)) != 0;
	*raw_low = ((uint64_t)unit << 32) | record;
	*raw_high = UINT64_C(0x8000000000000000) | record;
	return 0;
}

static int fault_ack_record(void *private, size_t unit, size_t record,
	uint64_t raw_low, uint64_t raw_high) {
	(void)private;
	if(raw_low != (((uint64_t)unit << 32) | record)
			|| raw_high != (UINT64_C(0x8000000000000000) | record))
		return -EINVAL;
	if(fault_ack_fail_after >= 0 && fault_ack_count >= fault_ack_fail_after)
		return -EIO;
	fault_ack_count++;
	fault_present_mask &= (uint16_t)~BIT(record);
	fault_status_value = fault_status_after_ack;
	return 0;
}

static int activation_event(uint8_t phase, size_t unit) {
	if(activation_fail_event >= 0
			&& activation_event_count == (size_t)activation_fail_event)
		return -EIO;
	activation_events[activation_event_count++] = phase * 8 + unit;
	return 0;
}

static int activation_fault_ready(void *private, size_t unit) {
	(void)private;
	vtd_activation_receipt_t receipt;
	if(vtd_activation_authority_state(activation_authority)
			!= VTD_RUNTIME_FAULT_COMMITTED
			|| vtd_activation_authority_receipt_read(activation_authority,
				&receipt) != 0
			|| !(receipt.fault_unmask_attempted_mask & BIT(unit)))
		return -EPERM;
	return activation_event(0, unit);
}

static int activation_install_root(void *private, size_t unit,
	uintptr_t root_physical) {
	const vtd_table_storage_t *storage = private;
	if(root_physical != storage->physical[unit][0]) return -EINVAL;
	vtd_activation_receipt_t receipt;
	if(vtd_activation_authority_state(activation_authority)
			!= VTD_RUNTIME_ROOT_COMMITTED
			|| vtd_activation_authority_receipt_read(activation_authority,
				&receipt) != 0
			|| !(receipt.root_committed_mask & BIT(unit)))
		return -EPERM;
	return activation_event(1, unit);
}

static int activation_invalidate_context(void *private, size_t unit) {
	(void)private;
	return activation_event(3, unit);
}

static int activation_invalidate_iotlb(void *private, size_t unit) {
	(void)private;
	return activation_event(4, unit);
}

static int activation_enable_translation(void *private, size_t unit) {
	(void)private;
	return activation_event(5, unit);
}

static int activation_translation_enabled(void *private, size_t unit,
		bool *enabled) {
	(void)private;
	int ret = activation_event(6, unit);
	if(ret == 0) *enabled = true;
	return ret;
}

static int activation_requesters_ready(void *private) {
	(void)private;
	return activation_event(7, 0);
}

static int activation_flush_write_buffer(void *private, size_t unit) {
	(void)private;
	return activation_event(2, unit);
}

static int table_writeback(void *private, const void *virtual_address,
	size_t size) {
	(void)private;
	if(!virtual_address || size != MEM_4K) return -EINVAL;
	if(table_writeback_fail_after >= 0
			&& table_writeback_count >= table_writeback_fail_after)
		return -EIO;
	table_writeback_count++;
	return 0;
}

static int table_page_allocate(void *private, uintptr_t *physical,
	void **virtual_address) {
	(void)private;
	static uint8_t pages[VTD_BLOCKED_TABLE_PAGES * 2][MEM_4K]
		__attribute__((aligned(MEM_4K)));
	if(table_page_fail_after >= 0
			&& table_page_allocated >= table_page_fail_after)
		return -ENOMEM;
	if(table_page_allocated >= (int)TEST_ARRAY_SIZE(pages)) return -ENOMEM;
	*physical = table_page_next + (uintptr_t)table_page_allocated * MEM_4K;
	*virtual_address = pages[table_page_allocated++];
	return 0;
}

static void table_page_free(void *private, uintptr_t physical,
	void *virtual_address) {
	(void)private;
	(void)physical;
	(void)virtual_address;
	table_page_freed++;
}

#define TEST_CAP_ND(value) ((uint64_t)(value))
#define TEST_CAP_SAGAW(value) ((uint64_t)(value) << 8)
#define TEST_CAP_MGAW(bits) ((uint64_t)((bits) - 1) << 16)
#define TEST_CAP_FRO(units) ((uint64_t)(units) << 24)
#define TEST_CAP_NFR(count) ((uint64_t)((count) - 1) << 40)
#define TEST_ECAP_IRO(units) ((uint64_t)(units) << 8)

static uint64_t test_capability(uint8_t sagaw, uint8_t mgaw) {
	return TEST_CAP_ND(2) | BIT(4) | BIT(7) | TEST_CAP_SAGAW(sagaw)
		| TEST_CAP_MGAW(mgaw) | TEST_CAP_FRO(0x20) | BIT(39)
		| TEST_CAP_NFR(4);
}

static dmar_drhd_capability_t test_raw_capability(uint16_t segment,
		uint64_t register_base, uint8_t sagaw, uint8_t mgaw) {
	return (dmar_drhd_capability_t) {
		.segment = segment,
		.register_base = register_base,
		.version = 0x10,
		.capability = test_capability(sagaw, mgaw),
		.extended_capability = BIT(0) | BIT(1) | TEST_ECAP_IRO(0x10),
	};
}

bool vtd_test(void) {
	dmar_drhd_capability_t raw = test_raw_capability(0, 0xfed90000,
		BIT(1), 48);
	vtd_unit_profile_t profile;
	TEST_CHECK(vtd_interpret_unit_capability(&raw, 48, &profile) == 0);
	TEST_CHECK(profile.version_major == 1 && profile.version_minor == 0
		&& profile.selected_agaw_bits == 39
		&& profile.second_level_levels == 3 && profile.context_aw == 1
		&& profile.physical_address_width_bits == 48
		&& profile.domain_count == 256 && profile.blocked_domain_id == 1
		&& profile.coherent && profile.caching_mode
		&& profile.write_buffer_flush_required
		&& profile.queued_invalidation_supported
		&& profile.page_selective_invalidation_supported
		&& profile.iotlb_register_offset == 0x100
		&& profile.fault_record_offset == 0x200
		&& profile.fault_record_count == 4
		&& profile.required_register_bytes == MEM_4K);

	raw = test_raw_capability(0, 0xfed90000, BIT(2), 48);
	TEST_CHECK(vtd_interpret_unit_capability(&raw, 48, &profile) == 0
		&& profile.selected_agaw_bits == 48
		&& profile.second_level_levels == 4 && profile.context_aw == 2);
	/* Skylake 实测：SAGAW 只有 48-bit，MGAW=HAW=39；仍选 48-bit AGAW（Linux 同）。 */
	raw = test_raw_capability(0, 0xfed90000, BIT(2), 39);
	TEST_CHECK(vtd_interpret_unit_capability(&raw, 39, &profile) == 0
		&& profile.selected_agaw_bits == 48
		&& profile.second_level_levels == 4 && profile.context_aw == 2
		&& profile.physical_address_width_bits == 39);
	raw.capability = test_capability(BIT(0), 48);
	TEST_CHECK(vtd_interpret_unit_capability(&raw, 48, &profile) == -ENOTSUP);
	raw = test_raw_capability(0, 0xfed90000, BIT(1), 48);
	raw.extended_capability &= ~BIT(0);
	TEST_CHECK(vtd_interpret_unit_capability(&raw, 48, &profile) == 0
		&& profile.table_writeback_required);
	raw.extended_capability = UINT64_MAX;
	TEST_CHECK(vtd_interpret_unit_capability(&raw, 48, &profile) == -EINVAL);

	pci_function_fact_t first = {
		.location = {.segment = 0, .bus = 0, .device = 1, .function = 0},
		.generation = 1, .incarnation = 1,
		.header_type = PCI_HEADER_TYPE_BRIDGE,
		.class_code = 0x06, .subclass = 0x04,
		.bridge_primary_bus = 0, .bridge_secondary_bus = 1,
		.bridge_subordinate_bus = 1, .bridge_bus_valid = true,
	};
	pci_function_fact_t second = {
		.location = {.segment = 1, .bus = 0, .device = 2, .function = 0},
		.generation = 1, .incarnation = 1,
		.header_type = PCI_HEADER_TYPE_NORMAL,
	};
	pci_function_fact_t host_bridge = {
		.location = {.segment = 0, .bus = 0, .device = 3, .function = 0},
		.generation = 1, .incarnation = 1,
		.header_type = PCI_HEADER_TYPE_NORMAL,
		.class_code = 0x06, .subclass = 0x00,
	};
	pci_topology_snapshot_t pci = {
		.functions = {first, second, host_bridge},
		.count = 3,
		.generation = 1,
	};
	dmar_topology_t topology = {
		.proof_generation = 7,
		.host_address_width = 48,
		.drhd_count = 2,
		.entry_count = 2,
		.proof_supported = true,
		.drhds = {{
			.segment = 0, .register_base = 0xfed90000, .include_all = true,
		}, {
			.segment = 1, .register_base = 0xfeda0000, .include_all = true,
		}},
	};
	dmar_capability_snapshot_t capabilities = {
		.topology_generation = 7,
		.drhd_count = 2,
		.drhds = {
			test_raw_capability(1, 0xfeda0000, BIT(1), 48),
			test_raw_capability(0, 0xfed90000, BIT(1), 48),
		},
	};
	vtd_activation_plan_t plan;
	x86_cache_set_test_config(&(x86_cache_config_t) {
		.line_size = 64,
		.writeback_method = X86_CACHE_WRITEBACK_CLFLUSH,
	});
	TEST_CHECK(vtd_build_activation_plan(&topology, &capabilities, &pci,
		&plan) == 0);
	TEST_CHECK(plan.topology_generation == 7 && plan.pci_generation == 1
		&& plan.unit_count == 2
		&& plan.requester_count == 2 && plan.legacy_mode
		&& plan.all_units_translation_disabled
		&& plan.all_requesters_uniquely_owned && plan.rmrr_absent
		&& plan.fault_handling_required && plan.invalidation_required
		&& plan.units[0].segment == 0 && plan.units[1].segment == 1
		&& plan.tables[0].root_page_count == 1
		&& plan.tables[0].context_page_count == VTD_CONTEXT_TABLE_COUNT
		&& plan.tables[0].blocked_second_level_page_count == 1
		&& plan.tables[0].cover_all_requester_ids
		&& plan.tables[0].require_dma32_table_pages
		&& plan.requesters[0].requester_id == 0x08
		&& plan.requesters[0].function.incarnation == first.incarnation
		&& plan.requesters[0].unit_index == 0
		&& plan.requesters[1].requester_id == 0x10
		&& plan.requesters[1].function.incarnation == second.incarnation
		&& plan.requesters[1].unit_index == 1);
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == 0);
	plan.requester_count--;
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == -ESTALE);
	plan.requester_count++;
	vtd_requester_plan_t second_requester = plan.requesters[1];
	plan.requesters[1] = plan.requesters[0];
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == -ESTALE);
	plan.requesters[1] = second_requester;
	pci.functions[0].incarnation++;
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == -ESTALE);
	pci.functions[0].incarnation--;
	plan.requesters[0].requester_id ^= 1;
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == -ESTALE);
	plan.requesters[0].requester_id ^= 1;
	uint8_t requester_unit = plan.requesters[0].unit_index;
	plan.requesters[0].unit_index = plan.unit_count;
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == -EINVAL);
	plan.requesters[0].unit_index = requester_unit;
	uint64_t requester_incarnation = plan.requesters[0].function.incarnation;
	plan.requesters[0].function.incarnation = 0;
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == -EINVAL);
	plan.requesters[0].function.incarnation = requester_incarnation;
	pci.generation++;
	TEST_CHECK(vtd_activation_plan_validate_pci(&plan, &pci) == -ESTALE);
	pci.generation--;
	dmar_register_windows_t register_windows = {
		.count = 2,
		.units = {{
			.physical_start = plan.units[0].register_base,
			.virtual_start = 0x1000,
			.byte_length = plan.units[0].required_register_bytes,
		}, {
			.physical_start = plan.units[1].register_base,
			.virtual_start = 0x2000,
			.byte_length = plan.units[1].required_register_bytes,
		}},
	};
	TEST_CHECK(vtd_register_windows_validate(&plan, &register_windows) == 0);
	register_windows.units[1].physical_start = plan.units[0].register_base;
	TEST_CHECK(vtd_register_windows_validate(&plan, &register_windows) == -EINVAL);
	register_windows.units[1].physical_start = plan.units[1].register_base;
	register_windows.units[1].byte_length =
		plan.units[1].required_register_bytes - 1;
	TEST_CHECK(vtd_register_windows_validate(&plan, &register_windows) == -EINVAL);
	register_windows.units[1].byte_length = plan.units[1].required_register_bytes;
	register_windows.units[1].virtual_start = UINTPTR_MAX
		- register_windows.units[1].byte_length + 1;
	TEST_CHECK(vtd_register_windows_validate(&plan, &register_windows)
		== -EOVERFLOW);
	memset(preflight_pci_commands, 0, sizeof(preflight_pci_commands));
	memset(preflight_status, 0, sizeof(preflight_status));
	memset(preflight_context_command, 0, sizeof(preflight_context_command));
	memset(preflight_iotlb_command, 0, sizeof(preflight_iotlb_command));
	vtd_pci_command_reader_t preflight_pci = {
		.read = preflight_pci_read,
		.private = &plan,
	};
	vtd_register32_io_t preflight32 = {
		.read32 = preflight_read32,
		.private = &plan,
	};
	vtd_register_io_t preflight64 = {
		.read64 = preflight_read64,
		.private = &plan,
	};
	vtd_preflight_receipt_t preflight_receipt;
	TEST_CHECK(vtd_preflight_requesters(&plan, &preflight_pci,
		&preflight_receipt) == 0);
	TEST_CHECK(preflight_receipt.requester_count == 2
		&& preflight_receipt.requester_checked_mask[0] == 0x3
		&& preflight_receipt.all_requesters_bus_master_disabled);
	preflight_pci_commands[1] = PCI_COMMAND_BUS_MASTER;
	TEST_CHECK(vtd_preflight_requesters(&plan, &preflight_pci,
		&preflight_receipt) == 0);
	TEST_CHECK(preflight_receipt.requester_checked_mask[0] == 0x3
		&& !preflight_receipt.all_requesters_bus_master_disabled
		&& preflight_receipt.active_requester_count == 1
		&& preflight_receipt.all_requesters_readable);
	preflight_pci_commands[1] = 0;
	TEST_CHECK(vtd_preflight_registers(&plan, &preflight32, &preflight64,
		&preflight_receipt) == 0);
	TEST_CHECK(preflight_receipt.unit_checked_mask == 0x3
		&& preflight_receipt.all_register_engines_idle);
	preflight_status[1] = VTD_GLOBAL_STATUS_TRANSLATION_ENABLED;
	TEST_CHECK(vtd_preflight_registers(&plan, &preflight32, &preflight64,
		&preflight_receipt) == -EBUSY);
	TEST_CHECK(preflight_receipt.unit_checked_mask == 0x1
		&& !preflight_receipt.all_register_engines_idle);
	preflight_status[1] = 0;
	preflight_context_command[0] = VTD_CONTEXT_COMMAND_INVALIDATION_BUSY;
	TEST_CHECK(vtd_preflight_registers(&plan, &preflight32, &preflight64,
		&preflight_receipt) == -EBUSY
		&& preflight_receipt.unit_checked_mask == 0);
	preflight_context_command[0] = 0;
	preflight_iotlb_command[0] = VTD_IOTLB_INVALIDATION_BUSY;
	TEST_CHECK(vtd_preflight_registers(&plan, &preflight32, &preflight64,
		&preflight_receipt) == -EBUSY
		&& preflight_receipt.unit_checked_mask == 0);
	preflight_iotlb_command[0] = 0;
	table_page_next = 0x100000;
	table_page_allocated = 0;
	table_page_freed = 0;
	vtd_table_storage_t storage;
	vtd_table_page_allocator_t table_allocator = {
		.allocate = table_page_allocate,
		.free = table_page_free,
	};
	TEST_CHECK(vtd_table_storage_allocate(&plan, &table_allocator,
		&storage) == 0);
	TEST_CHECK(storage.unit_count == 2
		&& storage.page_count[0] == VTD_BLOCKED_TABLE_PAGES
		&& storage.page_count[1] == VTD_BLOCKED_TABLE_PAGES
		&& storage.allocated_page_count[0] == VTD_BLOCKED_TABLE_PAGES
		&& storage.allocated_page_count[1] == VTD_BLOCKED_TABLE_PAGES
		&& table_page_allocated == VTD_BLOCKED_TABLE_PAGES * 2);
	TEST_CHECK(vtd_table_image_build(&plan, &storage) == 0);
	for(size_t unit = 0; unit < 2; ++unit) {
		uint64_t *root = storage.virtual_address[unit][0];
		uintptr_t blocked = storage.physical[unit][VTD_BLOCKED_TABLE_PAGES - 1];
		for(size_t bus = 0; bus < VTD_CONTEXT_TABLE_COUNT; ++bus) {
			TEST_CHECK(root[bus * 2]
				== (storage.physical[unit][1 + bus] | BIT(0)));
			TEST_CHECK(root[bus * 2 + 1] == 0);
		}
		uint64_t *first_context = storage.virtual_address[unit][1];
		uint64_t *last_context =
			storage.virtual_address[unit][VTD_CONTEXT_TABLE_COUNT];
		TEST_CHECK(first_context[0] == (blocked | BIT(0))
			&& first_context[1]
				== (((uint64_t)plan.tables[unit].blocked_domain_id << 8)
					| plan.units[unit].context_aw)
			&& last_context[510] == (blocked | BIT(0))
			&& last_context[511] == first_context[1]);
		const uint8_t *blocked_page =
			storage.virtual_address[unit][VTD_BLOCKED_TABLE_PAGES - 1];
		for(size_t byte = 0; byte < MEM_4K; ++byte)
			TEST_CHECK(blocked_page[byte] == 0);
	}
	vtd_table_publication_t publication;
	memset(&publication, 0x5a, sizeof(publication));
	table_writeback_count = 0;
	table_writeback_fail_after = -1;
	vtd_table_publisher_t publisher = {
		.writeback = table_writeback,
	};
	TEST_CHECK(vtd_table_image_publish(&plan, &storage, &publisher,
		&publication) == 0);
	TEST_CHECK(publication.unit_count == 2
		&& publication.unit_published[0]
		&& publication.unit_published[1]
		&& table_writeback_count == 0);
	plan.units[0].table_writeback_required = true;
	memset(&publication, 0x5a, sizeof(publication));
	table_writeback_count = 0;
	TEST_CHECK(vtd_table_image_publish(&plan, &storage, &publisher,
		&publication) == 0);
	TEST_CHECK(table_writeback_count == VTD_BLOCKED_TABLE_PAGES
		&& publication.unit_published[0]
		&& publication.unit_published[1]);
	vtd_table_publication_t unchanged_publication;
	memset(&unchanged_publication, 0x5a, sizeof(unchanged_publication));
	vtd_table_publication_t expected_publication = unchanged_publication;
	table_writeback_count = 0;
	table_writeback_fail_after = 2;
	TEST_CHECK(vtd_table_image_publish(&plan, &storage, &publisher,
		&unchanged_publication) == -EIO
		&& memcmp(&unchanged_publication, &expected_publication,
			sizeof(unchanged_publication)) == 0);
	table_writeback_fail_after = -1;
	vtd_activation_backend_t activation_backend = {
		.fault_ready = activation_fault_ready,
		.install_root = activation_install_root,
		.flush_write_buffer = activation_flush_write_buffer,
		.invalidate_context = activation_invalidate_context,
		.invalidate_iotlb = activation_invalidate_iotlb,
		.requesters_ready = activation_requesters_ready,
		.enable_translation = activation_enable_translation,
		.translation_enabled = activation_translation_enabled,
		.private = &storage,
	};
	vtd_activation_receipt_t activation_receipt;
	vtd_activation_authority_t authority;
	vtd_activation_authority_init(&authority, &plan);
	activation_authority = &authority;
	activation_event_count = 0;
	activation_fail_event = -1;
	TEST_CHECK(vtd_activate_published_tables(&plan, &storage, &publication,
		&activation_backend, &authority, &activation_receipt) == 0);
	TEST_CHECK(activation_event_count == 17);
	TEST_CHECK(vtd_activation_authority_state(&authority) == VTD_RUNTIME_ACTIVE);
	TEST_CHECK(activation_receipt.fault_unmask_attempted_mask == 0x3);
	TEST_CHECK(activation_receipt.fault_ready_mask == 0x3);
	TEST_CHECK(activation_receipt.root_committed_mask == 0x3);
	TEST_CHECK(activation_receipt.root_installed_mask == 0x3);
	TEST_CHECK(activation_receipt.write_buffer_flushed_mask == 0x3);
	TEST_CHECK(activation_receipt.context_invalidated_mask == 0x3);
	TEST_CHECK(activation_receipt.iotlb_invalidated_mask == 0x3);
	TEST_CHECK(activation_receipt.translation_command_mask == 0x3);
	TEST_CHECK(activation_receipt.translation_enabled_mask == 0x3);
	TEST_CHECK(activation_receipt.final_translation_enabled_mask == 0x3);
	TEST_CHECK(!activation_receipt.quarantine_required);
	const uint8_t expected_activation_events[] = {
		0, 1, 8, 9, 16, 17, 24, 25, 32, 33, 56, 40, 41, 48, 49, 48, 49,
	};
	TEST_CHECK(memcmp(activation_events, expected_activation_events,
		sizeof(expected_activation_events)) == 0);
	vtd_activation_authority_init(&authority, &plan);
	activation_event_count = 0;
	activation_fail_event = 5;
	TEST_CHECK(vtd_activate_published_tables(&plan, &storage, &publication,
		&activation_backend, &authority, &activation_receipt) == -EIO);
	TEST_CHECK(activation_receipt.fault_ready_mask == 0x3
		&& activation_receipt.root_committed_mask == 0x3
		&& activation_receipt.root_installed_mask == 0x3
		&& activation_receipt.write_buffer_flushed_mask == 0x1
		&& activation_receipt.context_invalidated_mask == 0
		&& activation_receipt.iotlb_invalidated_mask == 0
		&& activation_receipt.translation_enabled_mask == 0
		&& activation_receipt.first_error == -EIO
		&& activation_receipt.quarantine_required
		&& vtd_activation_authority_state(&authority)
			== VTD_RUNTIME_FATAL_STOP);
	vtd_activation_receipt_t retained_receipt;
	TEST_CHECK(vtd_activation_authority_receipt_read(&authority,
		&retained_receipt) == 0
		&& retained_receipt.first_error == -EIO
		&& retained_receipt.quarantine_required
		&& vtd_activation_authority_begin(&authority) == -EBUSY);
	activation_fail_event = -1;
	vtd_fault_log_t fault_log;
	vtd_fault_log_init(&fault_log);
	fault_log.current_epoch = 9;
	TEST_CHECK(vtd_fault_log_append(&fault_log, &plan, 1, 1234,
		VTD_FAULT_STATUS_PPF | (2U << VTD_FAULT_STATUS_FRI_SHIFT),
		UINT64_C(0x1122334455667788), UINT64_C(0x99aabbccddeeff00)) == 0);
	const vtd_fault_record_t *fault = vtd_fault_log_at(&fault_log, 0);
	TEST_CHECK(fault && fault->sequence == 1 && fault->epoch == 9
		&& fault->topology_generation == plan.topology_generation
		&& fault->timestamp_ns == 1234
		&& fault->register_base == plan.units[1].register_base
		&& fault->segment == plan.units[1].segment && fault->unit == 1
		&& fault->fault_status ==
			(VTD_FAULT_STATUS_PPF | (2U << VTD_FAULT_STATUS_FRI_SHIFT))
		&& fault->raw_low == UINT64_C(0x1122334455667788)
		&& fault->raw_high == UINT64_C(0x99aabbccddeeff00));
	for(size_t i = 1; i < VTD_FAULT_LOG_CAPACITY; ++i)
		TEST_CHECK(vtd_fault_log_append(&fault_log, &plan, 0, i, 0, i, i) == 0);
	TEST_CHECK(vtd_fault_log_append(&fault_log, &plan, 0, 0, 0, 0, 0)
		== -ENOSPC && fault_log.overflowed
		&& fault_log.count == VTD_FAULT_LOG_CAPACITY
		&& vtd_fault_log_at(&fault_log, VTD_FAULT_LOG_CAPACITY) == NULL);
	vtd_fault_log_init(&fault_log);
	vtd_fault_drain_backend_t fault_backend = {
		.read_status = fault_read_status,
		.read_record = fault_read_record,
		.ack_record = fault_ack_record,
		.clear_overflow = fault_clear_overflow,
	};
	vtd_fault_drain_receipt_t fault_receipt;
	fault_present_mask = BIT(0) | BIT(2);
	fault_status_value = 0;
	fault_status_after_ack = 0;
	fault_status_read_fail = 0;
	fault_clear_overflow_fail = 0;
	fault_read_order_count = 0;
	fault_ack_count = 0;
	fault_ack_fail_after = -1;
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5678,
		&fault_backend, &fault_receipt) == 0);
	TEST_CHECK(fault_receipt.scans == 2
		&& fault_receipt.inspected == 2 * plan.units[0].fault_record_count
		&& fault_receipt.persisted == 2 && fault_receipt.acknowledged == 2
		&& !fault_receipt.overflow_observed
		&& !fault_receipt.fail_stop_required && fault_log.count == 2
		&& fault_ack_count == 2);
	/* PPF=1 以 FRI 为起点，全环扫描（回绕）。 */
	vtd_fault_log_init(&fault_log);
	fault_read_order_count = 0;
	fault_ack_count = 0;
	fault_status_value = VTD_FAULT_STATUS_PPF
		| (2U << VTD_FAULT_STATUS_FRI_SHIFT);
	fault_status_after_ack = 0;
	fault_present_mask = BIT(0) | BIT(2);
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5679,
		&fault_backend, &fault_receipt) == 0);
	TEST_CHECK(fault_receipt.scans == 2 && fault_receipt.inspected == 8
		&& fault_receipt.persisted == 2
		&& fault_receipt.acknowledged == 2 && fault_log.count == 2);
	TEST_CHECK(fault_read_order_count == 8
		&& fault_read_order[0] == 2 && fault_read_order[1] == 3
		&& fault_read_order[2] == 0 && fault_read_order[3] == 1
		&& fault_read_order[4] == 0 && fault_read_order[5] == 1);
	/* FRI 越界、未知 status bit、PPF 持续不清都 fail-stop。 */
	vtd_fault_log_init(&fault_log);
	fault_status_value = VTD_FAULT_STATUS_PPF
		| ((uint32_t)plan.units[0].fault_record_count
			<< VTD_FAULT_STATUS_FRI_SHIFT);
	fault_present_mask = 0;
	fault_read_order_count = 0;
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5680,
		&fault_backend, &fault_receipt) == -EIO);
	TEST_CHECK(fault_receipt.fail_stop_required && fault_receipt.scans == 1
		&& fault_receipt.inspected == 0);
	fault_status_value = BIT(3);
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5681,
		&fault_backend, &fault_receipt) == -EIO);
	TEST_CHECK(fault_receipt.fail_stop_required && fault_receipt.scans == 1);
	fault_status_value = VTD_FAULT_STATUS_PPF;
	fault_present_mask = 0;
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5682,
		&fault_backend, &fault_receipt) == -EIO);
	TEST_CHECK(fault_receipt.fail_stop_required
		&& fault_receipt.scans == VTD_FAULT_DRAIN_MAX_SCANS);
	/* PFO：先持久化永久 overflow event、exact-bit W1C，再 fail-stop。 */
	vtd_fault_log_init(&fault_log);
	fault_present_mask = BIT(0);
	fault_status_value = VTD_FAULT_STATUS_PFO | VTD_FAULT_STATUS_PPF;
	fault_status_after_ack = VTD_FAULT_STATUS_PFO;
	fault_ack_count = 0;
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5683,
		&fault_backend, &fault_receipt) == -EIO);
	TEST_CHECK(fault_receipt.overflow_observed
		&& fault_receipt.fail_stop_required && fault_receipt.persisted == 1
		&& fault_receipt.acknowledged == 1
		&& fault_log.hardware_overflow_count == 1
		&& fault_log.last_overflow_fault_status
			== VTD_FAULT_STATUS_PFO
		&& fault_log.last_overflow_timestamp_ns == 5683
		&& fault_log.last_overflow_unit == 0
		&& fault_status_value == 0);
	vtd_fault_log_init(&fault_log);
	fault_status_value = VTD_FAULT_STATUS_PFO;
	fault_clear_overflow_fail = 1;
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5684,
		&fault_backend, &fault_receipt) == -EIO);
	TEST_CHECK(fault_receipt.overflow_observed
		&& fault_receipt.fail_stop_required
		&& fault_log.hardware_overflow_count == 1
		&& fault_status_value == VTD_FAULT_STATUS_PFO);
	fault_clear_overflow_fail = 0;
	fault_status_read_fail = 1;
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5685,
		&fault_backend, &fault_receipt) == -EIO);
	TEST_CHECK(fault_receipt.fail_stop_required && fault_receipt.scans == 0);
	fault_status_read_fail = 0;
	vtd_fault_log_init(&fault_log);
	fault_status_value = 0;
	fault_status_after_ack = 0;
	fault_present_mask = BIT(0) | BIT(2);
	fault_ack_count = 0;
	fault_ack_fail_after = 1;
	TEST_CHECK(vtd_fault_drain_unit(&fault_log, &plan, 0, 5678,
		&fault_backend, &fault_receipt) == -EIO);
	TEST_CHECK(fault_receipt.persisted == 2
		&& fault_receipt.acknowledged == 1
		&& fault_receipt.fail_stop_required && fault_log.count == 2);
	fault_ack_fail_after = -1;
	vtd_fault_log_init(&fault_log);
	memset(legacy_fault_low, 0, sizeof(legacy_fault_low));
	memset(legacy_fault_high, 0, sizeof(legacy_fault_high));
	legacy_fault_low[0] = UINT64_C(0x12345000);
	legacy_fault_high[0] = VTD_LEGACY_FAULT_RECORD_VALID | 0x20;
	legacy_fault_low[2] = UINT64_C(0x6789a000);
	legacy_fault_high[2] = VTD_LEGACY_FAULT_RECORD_VALID | 0x40;
	register_event_count = 0;
	vtd_register32_io_t register32_io = {
		.read32 = register_read32,
		.write32 = register_write32,
	};
	vtd_register_io_t register_io = {
		.read64 = register_read64,
		.write64 = register_write64,
		.private = &plan,
	};
	legacy_fault_status = 0;
	TEST_CHECK(vtd_fault_drain_legacy(&fault_log, &plan, 0, 9012,
		&register32_io, &register_io, &fault_receipt) == 0);
	uint32_t fault_base = plan.units[0].fault_record_offset;
	TEST_CHECK(fault_receipt.scans == 2
		&& register_event_count == 12
		&& register_offsets[0] == fault_base + 8
		&& register_offsets[1] == fault_base
		&& register_offsets[2] == fault_base + 8
		&& register_values[2] == VTD_LEGACY_FAULT_RECORD_VALID
		&& register_offsets[3] == fault_base + 24
		&& register_offsets[4] == fault_base + 40
		&& register_offsets[5] == fault_base + 32
		&& register_offsets[6] == fault_base + 40
		&& register_values[6] == VTD_LEGACY_FAULT_RECORD_VALID
		&& register_offsets[7] == fault_base + 56
		&& fault_log.count == 2);
	vtd_fault_readiness_backend_t readiness_backend = {
		.mask = readiness_mask,
		.allocate_vector = readiness_allocate,
		.register_handler = readiness_register,
		.program_msi = readiness_program,
		.initial_drain = readiness_drain,
		.unmask = readiness_unmask,
		.wait_quiet = readiness_wait_quiet,
		.read_epoch = readiness_read_epoch,
		.post_drain = readiness_post_drain,
		.unregister_handler = readiness_unregister,
		.cancel_vector = readiness_cancel,
		.retire_vector = readiness_retire,
	};
	readiness_epoch_values[0] = 0x1234;
	readiness_epoch_values[1] = 0x5678;
	vtd_fault_readiness_receipt_t readiness_receipt;
	vtd_activation_authority_init(&authority, &plan);
	readiness_event_count = 0;
	readiness_fail_event = -1;
	TEST_CHECK(vtd_fault_readiness_prepare(&plan, &readiness_backend,
		&authority, &readiness_receipt) == 0);
	TEST_CHECK(readiness_receipt.fault_epoch[0] == 0x1234
		&& readiness_receipt.fault_epoch[1] == 0x5678
		&& readiness_receipt.masked_mask == 0x3
		&& readiness_receipt.vector_allocated_mask == 0x3
		&& readiness_receipt.handler_registered_mask == 0x3
		&& readiness_receipt.msi_programmed_mask == 0x3
		&& readiness_receipt.initial_drain_mask == 0x3
		&& readiness_receipt.unmasked_mask == 0x3
		&& readiness_receipt.quiet_mask == 0x3
		&& readiness_receipt.post_drain_mask == 0x3
		&& !readiness_receipt.quarantine_required
		&& readiness_event_count == 16
		&& vtd_activation_authority_state(&authority)
			== VTD_RUNTIME_FAULT_COMMITTED);
	const uint8_t expected_readiness_events[] = {
		0, 1, 8, 9, 16, 17, 24, 25, 32, 33, 40, 41, 48, 49, 72, 73,
	};
	TEST_CHECK(memcmp(readiness_events, expected_readiness_events,
		sizeof(expected_readiness_events)) == 0);
	activation_event_count = 0;
	activation_fail_event = -1;
	activation_authority = &authority;
	TEST_CHECK(vtd_activate_published_tables(&plan, &storage, &publication,
		&activation_backend, &authority, &activation_receipt) == 0);
	TEST_CHECK(vtd_activation_authority_state(&authority) == VTD_RUNTIME_ACTIVE
		&& activation_receipt.fault_epoch[0] == 0x1234
		&& activation_receipt.fault_epoch[1] == 0x5678
		&& activation_receipt.fault_unmask_attempted_mask == 0x3
		&& activation_receipt.final_translation_enabled_mask == 0x3);
	vtd_activation_authority_init(&authority, &plan);
	readiness_event_count = 0;
	readiness_fail_event = 6;
	TEST_CHECK(vtd_fault_readiness_prepare(&plan, &readiness_backend,
		&authority, &readiness_receipt) == -EIO);
	TEST_CHECK(readiness_receipt.msi_program_attempted_mask == 0x1
		&& readiness_receipt.msi_programmed_mask == 0
		&& readiness_receipt.msi_remasked_mask == 0x1
		&& readiness_receipt.vector_allocated_mask == 0
		&& readiness_receipt.handler_registered_mask == 0
		&& readiness_receipt.vector_retired_mask == 0x1
		&& !readiness_receipt.quarantine_required
		&& vtd_activation_authority_state(&authority)
			== VTD_RUNTIME_FAILED_PRE_ROOT);
	vtd_activation_authority_init(&authority, &plan);
	readiness_event_count = 0;
	readiness_fail_event = 8;
	TEST_CHECK(vtd_fault_readiness_prepare(&plan, &readiness_backend,
		&authority, &readiness_receipt) == -EIO);
	TEST_CHECK(readiness_receipt.unmasked_mask == 0
		&& readiness_receipt.vector_allocated_mask == 0
		&& readiness_receipt.handler_registered_mask == 0
		&& readiness_receipt.vector_retired_mask == 0x3
		&& !readiness_receipt.quarantine_required
		&& vtd_activation_authority_state(&authority)
			== VTD_RUNTIME_FAILED_PRE_ROOT);
	vtd_activation_authority_init(&authority, &plan);
	readiness_event_count = 0;
	readiness_fail_event = 10;
	TEST_CHECK(vtd_fault_readiness_prepare(&plan, &readiness_backend,
		&authority, &readiness_receipt) == -EIO);
	TEST_CHECK(readiness_receipt.unmasked_mask == 0
		&& readiness_receipt.vector_allocated_mask == 0x3
		&& readiness_receipt.handler_registered_mask == 0x3
		&& readiness_receipt.unmask_attempted_mask == 0x1
		&& readiness_receipt.remasked_mask == 0x1
		&& readiness_receipt.quarantine_required
		&& vtd_activation_authority_state(&authority)
			== VTD_RUNTIME_FATAL_STOP);
	vtd_activation_authority_init(&authority, &plan);
	readiness_event_count = 0;
	readiness_fail_event = 12;
	TEST_CHECK(vtd_fault_readiness_prepare(&plan, &readiness_backend,
		&authority, &readiness_receipt) == -EIO);
	TEST_CHECK(readiness_receipt.unmasked_mask == 0x3
		&& readiness_receipt.quiet_mask == 0
		&& readiness_receipt.post_drain_mask == 0
		&& readiness_receipt.remasked_mask == 0x3
		&& readiness_receipt.quarantine_required
		&& vtd_activation_authority_state(&authority)
			== VTD_RUNTIME_FATAL_STOP);
	readiness_fail_event = -1;
	vtd_fault_msi_t fault_msi;
	TEST_CHECK(vtd_fault_msi_build(3, 0x40, &fault_msi) == 0);
	TEST_CHECK(fault_msi.address == 0xfee03000
		&& fault_msi.upper_address == 0 && fault_msi.data == 0x40);
	vtd_fault_decoded_t decoded_fault;
	TEST_CHECK(vtd_fault_decode(
		UINT64_C(0x123456789abcdeff),
		VTD_LEGACY_FAULT_RECORD_VALID | BIT(31)
			| (UINT64_C(0x4321) << 40) | (UINT64_C(0x24) << 32)
			| UINT64_C(0x0020), &decoded_fault) == 0);
	TEST_CHECK(decoded_fault.present && decoded_fault.is_write
		&& decoded_fault.pasid_valid && decoded_fault.reason == 0x24
		&& decoded_fault.requester_id == 0x20
		&& decoded_fault.pasid == 0x4321
		&& decoded_fault.fault_information == UINT64_C(0x123456789abcd000));
	TEST_CHECK(vtd_fault_decode(0, 0, &decoded_fault) == -EINVAL);
	TEST_CHECK(vtd_fault_msi_build(256, 0x40, &fault_msi) == -EINVAL);
	fault_event_control = BIT(30);
	register32_event_count = 0;
	TEST_CHECK(vtd_fault_msi_build(3, 0x40, &fault_msi) == 0);
	fault_event_control = VTD_FAULT_EVENT_MASKED;
	fault_event_upper_address = 0;
	fault_event_address = 0;
	fault_event_data = 0;
	TEST_CHECK(vtd_fault_event_reset_validate(&register32_io, 0) == 0
		&& register32_event_count == 4);
	fault_event_address = 1;
	TEST_CHECK(vtd_fault_event_reset_validate(&register32_io, 0) == -EIO);
	fault_event_address = 0;
	fault_event_control = BIT(30);
	register32_event_count = 0;
	TEST_CHECK(vtd_fault_event_program_masked(&register32_io, 0,
		&fault_msi) == 0);
	TEST_CHECK(register32_event_count == 5
		&& register32_offsets[0] == VTD_FAULT_EVENT_CONTROL_OFFSET
		&& register32_offsets[1] == VTD_FAULT_EVENT_CONTROL_OFFSET
		&& register32_values[1] == (BIT(30) | VTD_FAULT_EVENT_MASKED)
		&& register32_offsets[2] == VTD_FAULT_EVENT_UPPER_ADDRESS_OFFSET
		&& register32_values[2] == 0
		&& register32_offsets[3] == VTD_FAULT_EVENT_ADDRESS_OFFSET
		&& register32_values[3] == 0xfee03000
		&& register32_offsets[4] == VTD_FAULT_EVENT_DATA_OFFSET
		&& register32_values[4] == 0x40);
	TEST_CHECK(vtd_fault_event_unmask(&register32_io, 0) == 0);
	TEST_CHECK(register32_event_count == 7
		&& register32_offsets[5] == VTD_FAULT_EVENT_CONTROL_OFFSET
		&& register32_offsets[6] == VTD_FAULT_EVENT_CONTROL_OFFSET
		&& register32_values[6] == BIT(30));
	fault_event_control = VTD_FAULT_EVENT_PENDING;
	register32_event_count = 0;
	TEST_CHECK(vtd_fault_event_wait_quiet(&register32_io, 0, 1) == -ETIMEDOUT
		&& register32_event_count >= 1
		&& register32_offsets[0] == VTD_FAULT_EVENT_CONTROL_OFFSET);
	fault_event_control = 0;
	register32_event_count = 0;
	TEST_CHECK(vtd_fault_event_wait_quiet(&register32_io, 0, 100000000) == 0
		&& vtd_fault_event_wait_quiet(NULL, 0, 1) == -EINVAL
		&& vtd_fault_event_wait_quiet(&register32_io, 0, 0) == -EINVAL
		&& register32_event_count == 1);
	legacy_fault_low[0] = UINT64_C(0x12345000);
	legacy_fault_high[0] = VTD_LEGACY_FAULT_RECORD_VALID | 0x20;
	legacy_fault_low[2] = UINT64_C(0x6789a000);
	legacy_fault_high[2] = VTD_LEGACY_FAULT_RECORD_VALID | 0x40;
	legacy_fault_status = 0;
	vtd_fault_runtime_t fault_runtime;
	TEST_CHECK(vtd_fault_runtime_init(&fault_runtime, &plan, &register32_io,
		&register_io, 0) == 0 && fault_runtime.log.count == 0);
	register_event_count = 0;
	TEST_CHECK(vtd_fault_runtime_handle(&fault_runtime, 10001) == 0
		&& fault_runtime.interrupt_count == 1
		&& fault_runtime.log.count == 2 && !fault_runtime.fail_stop);
	register_event_count = 0;
	register_values[0] = 0;
	TEST_CHECK(vtd_fault_runtime_handle(&fault_runtime, 10002) == 0
		&& fault_runtime.interrupt_count == 2
		&& fault_runtime.log.count == 2);
	uint64_t runtime_epoch = 0;
	TEST_CHECK(vtd_fault_runtime_begin_epoch(&fault_runtime,
		&runtime_epoch) == 0 && runtime_epoch == 1
		&& fault_runtime.log.current_epoch == 1);
	legacy_fault_high[0] = VTD_LEGACY_FAULT_RECORD_VALID | 0x20;
	legacy_fault_high[2] = VTD_LEGACY_FAULT_RECORD_VALID | 0x40;
	register_event_count = 0;
	TEST_CHECK(vtd_fault_runtime_handle(&fault_runtime, 10004) == 0
		&& fault_runtime.log.count == 4
		&& fault_runtime.log.records[2].epoch == 1
		&& fault_runtime.log.records[3].epoch == 1);
	vtd_fault_runtime_t overflow_runtime;
	TEST_CHECK(vtd_fault_runtime_init(&overflow_runtime, &plan,
		&register32_io, &register_io, 0) == 0);
	overflow_runtime.log.current_epoch = UINT64_MAX;
	TEST_CHECK(vtd_fault_runtime_begin_epoch(&overflow_runtime,
		&runtime_epoch) == -EOVERFLOW && overflow_runtime.fail_stop
		&& overflow_runtime.log.current_epoch == UINT64_MAX);
	legacy_fault_high[0] = VTD_LEGACY_FAULT_RECORD_VALID;
	fault_runtime.register_io = NULL;
	TEST_CHECK(vtd_fault_runtime_handle(&fault_runtime, 10003) == -EPERM
		&& fault_runtime.fail_stop == false);
	vtd_table_storage_release(&table_allocator, &storage);
	TEST_CHECK(table_page_freed == VTD_BLOCKED_TABLE_PAGES * 2);
	table_page_allocated = 0;
	table_page_freed = 0;
	table_page_fail_after = VTD_BLOCKED_TABLE_PAGES + 1;
	TEST_CHECK(vtd_table_storage_allocate(&plan, &table_allocator,
		&storage) == -ENOMEM);
	TEST_CHECK(table_page_freed == VTD_BLOCKED_TABLE_PAGES + 1);
	table_page_fail_after = -1;

	vtd_activation_plan_t unchanged;
	memset(&unchanged, 0x5a, sizeof(unchanged));
	vtd_activation_plan_t expected = unchanged;
	topology.drhd_count = DMAR_MAX_DRHDS + 1;
	TEST_CHECK(vtd_build_activation_plan(&topology, &capabilities, &pci,
		&unchanged) == -EINVAL
		&& memcmp(&unchanged, &expected, sizeof(unchanged)) == 0);
	topology.drhd_count = 2;
	topology.rmrr_count = 1;
	vtd_activation_plan_t with_rmrr;
	memset(&with_rmrr, 0x5a, sizeof(with_rmrr));
	TEST_CHECK(vtd_build_activation_plan(&topology, &capabilities, &pci,
		&with_rmrr) == 0 && !with_rmrr.rmrr_absent
		&& with_rmrr.unit_count == 2);
	topology.rmrr_count = 0;
	capabilities.topology_generation = 8;
	TEST_CHECK(vtd_build_activation_plan(&topology, &capabilities, &pci,
		&unchanged) == -EINVAL
		&& memcmp(&unchanged, &expected, sizeof(unchanged)) == 0);
	capabilities.topology_generation = 7;
	topology.drhds[1].include_all = false;
	TEST_CHECK(vtd_build_activation_plan(&topology, &capabilities, &pci,
		&unchanged) == -ENODEV
		&& memcmp(&unchanged, &expected, sizeof(unchanged)) == 0);
	topology.drhds[1].include_all = true;
	capabilities.drhds[0].extended_capability &= ~BIT(0);
	x86_cache_set_test_config(NULL);
	TEST_CHECK(vtd_build_activation_plan(&topology, &capabilities, &pci,
		&unchanged) == -ENOTSUP
		&& memcmp(&unchanged, &expected, sizeof(unchanged)) == 0);

	/* A2：认领期 requester 审计（纯解析，不读硬件） */
	{
		pci_function_fact_t target = second;
		pci_topology_snapshot_t snap = {
			.functions = {second},
			.count = 1,
			.generation = 1,
		};
		vtd_requester_audit_t audit;
		TEST_CHECK(vtd_requester_audit_resolve(&topology, &snap, &target,
			&audit) == 0);
		TEST_CHECK(audit.unit_index == 1
			&& audit.requester_id == 16
			&& audit.topology_generation == topology.proof_generation
			&& !audit.explicit_scope);

		pci_function_fact_t stale = second;
		stale.incarnation++;
		TEST_CHECK(vtd_requester_audit_resolve(&topology, &snap, &stale,
			&audit) == -ESTALE);

		topology.drhds[1].include_all = false;
		TEST_CHECK(vtd_requester_audit_resolve(&topology, &snap, &target,
			&audit) == -ENODEV);
		topology.drhds[1].include_all = true;
	}
	return true;
}
