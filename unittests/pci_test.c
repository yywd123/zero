#include <drv/pci.h>

#include <string.h>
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

static void pci_probe_test_configure(uint16_t command,
		const uint32_t *bars, const uint32_t *size_masks, size_t size_mask_count) {
	memset(&pci_probe_state, 0, sizeof(pci_probe_state));
	pci_probe_state.command = command;
	if(bars) memcpy(pci_probe_state.bars, bars, sizeof(pci_probe_state.bars));
	if(size_masks && size_mask_count > 0)
		memcpy(pci_probe_state.size_masks, size_masks,
			size_mask_count * sizeof(*size_masks));
}

static void pci_probe_test_configure_function(
		const pci_function_runtime_state_t *runtime,
		uint16_t command, const uint32_t *size_masks, size_t size_mask_count) {
	pci_probe_test_configure(command, runtime->raw_bars, size_masks,
		size_mask_count);
}

static void pci_probe_test_clear_bar_cache(pci_function_runtime_state_t *runtime) {
	memset(runtime->cached_bar_info, 0, sizeof(runtime->cached_bar_info));
	runtime->bar_probed_mask = 0;
	runtime->bar_valid_mask = 0;
}

static bool pci_probe_test_reset_function(pci_function_fact_t *fact,
		pci_function_runtime_state_t *runtime) {
	memset(fact, 0, sizeof(*fact));
	fact->generation = 1;
	fact->incarnation = 1;
	return pci_function_runtime_state_init(runtime, fact) == 0;
}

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

typedef struct pci_quiesce_test_state {
	uint16_t commands[8];
	uint32_t writes;
	bool ignore_write;
	bool bad_read;
} pci_quiesce_test_state_t;

static uint32_t pci_quiesce_test_read(void *context,
		const pci_function_location_t *location, uint16_t offset, int width) {
	pci_quiesce_test_state_t *state = context;
	if(state->bad_read)
		return UINT32_MAX;
	if(offset != PCI_CONFIG_COMMAND || width != 2 || !location
			|| location->device >= 8)
		return UINT32_MAX;
	return state->commands[location->device];
}

static void pci_quiesce_test_write(void *context,
		const pci_function_location_t *location, uint16_t offset,
		uint32_t value, int width) {
	pci_quiesce_test_state_t *state = context;
	if(offset != PCI_CONFIG_COMMAND || width != 2 || !location
			|| location->device >= 8)
		return;
	state->writes++;
	if(!state->ignore_write)
		state->commands[location->device] = (uint16_t)value;
}

static pci_function_fact_t pci_quiesce_test_fact(uint8_t device,
		uint8_t class_code, uint8_t header_type) {
	pci_function_fact_t fact = {0};
	fact.location = (pci_function_location_t) {
		.segment = 0, .bus = 0, .device = device, .function = 0,
	};
	fact.generation = 1;
	fact.incarnation = 1;
	fact.vendor_id = 0x8086;
	fact.device_id = 0x1234;
	fact.class_code = class_code;
	fact.header_type = header_type;
	if(header_type == PCI_HEADER_TYPE_BRIDGE) {
		fact.bridge_primary_bus = 0;
		fact.bridge_secondary_bus = 1;
		fact.bridge_subordinate_bus = 1;
		fact.bridge_bus_valid = true;
	}
	return fact;
}

static bool pci_quiesce_unit(void) {
	pci_topology_snapshot_t snapshot = {0};
	snapshot.generation = 1;
	snapshot.count = 3;
	snapshot.functions[0] = pci_quiesce_test_fact(2, 0x03,
		PCI_HEADER_TYPE_NORMAL); /* iGPU-like endpoint */
	snapshot.functions[1] = pci_quiesce_test_fact(3, 0x0c,
		PCI_HEADER_TYPE_NORMAL); /* xHCI-like endpoint */
	snapshot.functions[2] = pci_quiesce_test_fact(1, 0x06,
		PCI_HEADER_TYPE_BRIDGE); /* bridge-like */
	pci_quiesce_test_state_t state = {0};
	state.commands[2] = PCI_COMMAND_MEMORY_SPACE
		| PCI_COMMAND_BUS_MASTER;
	state.commands[3] = PCI_COMMAND_MEMORY_SPACE;
	state.commands[1] = PCI_COMMAND_MEMORY_SPACE
		| PCI_COMMAND_BUS_MASTER;
	pci_config_access_ops_t ops = {
		.read = pci_quiesce_test_read,
		.write = pci_quiesce_test_write,
		.context = &state,
	};
	pci_endpoint_quiesce_receipt_t receipt = {0};
	TEST_CHECK(pci_endpoint_quiesce(&snapshot, &ops, &receipt) == 0);
	TEST_CHECK(receipt.functions_checked == 3);
	TEST_CHECK(receipt.endpoints_checked == 2);
	TEST_CHECK(receipt.non_endpoints_skipped == 1);
	TEST_CHECK(receipt.bus_master_cleared == 1);
	TEST_CHECK(receipt.first_error == 0);
	TEST_CHECK(state.writes == 1);
	TEST_CHECK(state.commands[2] == PCI_COMMAND_MEMORY_SPACE);
	TEST_CHECK(state.commands[3] == PCI_COMMAND_MEMORY_SPACE);
	TEST_CHECK(state.commands[1] == (PCI_COMMAND_MEMORY_SPACE
		| PCI_COMMAND_BUS_MASTER));

	pci_quiesce_test_state_t read_fail = state;
	read_fail.bad_read = true;
	ops.context = &read_fail;
	TEST_CHECK(pci_endpoint_quiesce(&snapshot, &ops, &receipt) == -EIO);
	TEST_CHECK(receipt.first_error == -EIO);

	pci_quiesce_test_state_t write_ignored = state;
	write_ignored.commands[2] = PCI_COMMAND_MEMORY_SPACE
		| PCI_COMMAND_BUS_MASTER;
	write_ignored.ignore_write = true;
	ops.context = &write_ignored;
	TEST_CHECK(pci_endpoint_quiesce(&snapshot, &ops, &receipt) == -EIO);
	TEST_CHECK(receipt.first_error == -EIO);
	return true;
}

bool pci_test(void) {
	pci_function_location_t first_location = {
		.segment = 0, .bus = 2, .device = 3, .function = 0,
	};
	pci_function_location_t sibling_location = first_location;
	sibling_location.function = 1;
	TEST_CHECK(!pci_function_location_equal(&first_location, &sibling_location));
	TEST_CHECK(pci_function_location_same_device(&first_location,
		&sibling_location));
	sibling_location.device = 4;
	TEST_CHECK(!pci_function_location_same_device(&first_location,
		&sibling_location));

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

	pci_function_fact_t function;
	pci_function_runtime_state_t runtime = {0};
	pci_bar_info_t info;

	TEST_CHECK(pci_probe_test_reset_function(&function, &runtime));
	memset(&info, 0, sizeof(info));

	const pci_probe_test_backend_t backend = {
		.read = pci_probe_test_read,
		.write = pci_probe_test_write,
		.fact = &function,
		.runtime = &runtime,
	};
	pci_probe_set_test_backend(&backend);
	pci_function_identity_t identity =
		pci_function_identity_from_fact(&function);

	function.header_type = PCI_HEADER_TYPE_NORMAL;
	runtime.raw_bars[0] = 0x12345004;
	runtime.raw_bars[1] = 0x00000002;
	const uint32_t initial_size_masks[] = {0xfffff004, 0xffffffff};
	pci_probe_test_configure_function(&runtime, 0, initial_size_masks,
		TEST_ARRAY_SIZE(initial_size_masks));
	TEST_CHECK(!pci_function_bar_is_high_half(&function, &runtime, 0));
	TEST_CHECK(pci_function_bar_is_high_half(&function, &runtime, 1));
	TEST_CHECK(pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(info.addr == 0x0000000212345000ULL);
	pci_function_identity_t copied_identity = identity;
	TEST_CHECK(pci_function_query_bar_info(&copied_identity, 0, &info));
	pci_function_identity_t stale = identity;
	stale.incarnation++;
	TEST_CHECK(!pci_function_query_bar_info(&stale, 0, &info)
		&& info.addr == 0);
	stale = identity;
	stale.generation++;
	TEST_CHECK(!pci_function_query_bar_info(&stale, 0, &info)
		&& info.addr == 0);
	TEST_CHECK(!pci_function_query_bar_info(&identity, 1, &info));
	TEST_CHECK(info.addr == 0);
	TEST_CHECK(runtime.bar_probed_mask == 0b11 && runtime.bar_valid_mask == 0b1);

	/* 高半 DWORD 即使位模式像 64-bit low，也不能吞掉后一个独立 BAR。 */
	runtime.raw_bars[1] = 0x00000004;
	runtime.raw_bars[2] = 0xabcdf000;
	TEST_CHECK(pci_function_bar_is_high_half(&function, &runtime, 1));
	TEST_CHECK(!pci_function_bar_is_high_half(&function, &runtime, 2));

	/* 64-bit BAR 必须在当前 header 的真实 BAR 范围内有高半。 */
	function.header_type = PCI_HEADER_TYPE_BRIDGE;
	runtime.raw_bars[1] = 0x12345004;
	runtime.raw_bars[2] = 0xabcdef01;
	pci_probe_test_clear_bar_cache(&runtime);
	TEST_CHECK(!pci_function_query_bar_info(&identity, 1, &info));
	TEST_CHECK(info.addr == 0);

	function.header_type = PCI_HEADER_TYPE_CARDBUS;
	runtime.raw_bars[0] = 0x12345004;
	pci_probe_test_clear_bar_cache(&runtime);
	TEST_CHECK(!pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(info.addr == 0);

	/* MMIO type bits 11b 是保留编码，不能被当成 64-bit BAR。 */
	function.header_type = PCI_HEADER_TYPE_NORMAL;
	runtime.raw_bars[0] = 0x12345006;
	runtime.raw_bars[1] = 0x00000002;
	pci_probe_test_clear_bar_cache(&runtime);
	TEST_CHECK(!pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(info.addr == 0);

	TEST_CHECK(pci_bar_size32(0xfffff000U, false) == 0x1000);
	TEST_CHECK(pci_bar_size32(0xffffff01U, true) == 0x100);
	TEST_CHECK(pci_bar_size32(0, false) == 0);

	TEST_CHECK(pci_probe_test_reset_function(&function, &runtime));
	function.header_type = PCI_HEADER_TYPE_NORMAL;
	runtime.raw_bars[0] = 0x12345004;
	runtime.raw_bars[1] = 0x00000002;
	const uint32_t size_masks[] = {0xfffff004, 0xffffffff};
	pci_probe_test_configure_function(&runtime,
		PCI_COMMAND_IO_SPACE | PCI_COMMAND_MEMORY_SPACE | PCI_COMMAND_BUS_MASTER,
		size_masks, TEST_ARRAY_SIZE(size_masks));
	TEST_CHECK(pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(info.addr == 0x0000000212345000ULL);
	TEST_CHECK(info.size == 0x1000);
	TEST_CHECK(info.flags == PCI_BAR_INFO_MMIO_64BITS);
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
	TEST_CHECK(pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(pci_probe_state.command_writes == 2);
	TEST_CHECK(pci_probe_state.bar_writes == 4);
	TEST_CHECK(pci_probe_state.write_count == 6);

	TEST_CHECK(pci_probe_test_reset_function(&function, &runtime));
	function.header_type = PCI_HEADER_TYPE_NORMAL;
	runtime.raw_bars[0] = 0x10000000;
	runtime.raw_bars[1] = 0x20000000;
	const uint32_t mmio32_size_mask[] = {0xfffff000};
	pci_probe_test_configure_function(&runtime, PCI_COMMAND_MEMORY_SPACE,
		mmio32_size_mask, TEST_ARRAY_SIZE(mmio32_size_mask));
	TEST_CHECK(pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(info.addr == 0x10000000
		&& info.size == 0x1000
		&& info.flags == 0);

	TEST_CHECK(pci_probe_test_reset_function(&function, &runtime));
	function.header_type = PCI_HEADER_TYPE_NORMAL;
	runtime.raw_bars[0] = 0x12345000;
	const uint32_t ignored_size_mask[] = {0x12345000};
	pci_probe_test_configure_function(&runtime, PCI_COMMAND_MEMORY_SPACE,
		ignored_size_mask, TEST_ARRAY_SIZE(ignored_size_mask));
	/* An ignored sizing write reads the original BAR, not a valid size mask. */
	pci_probe_state.size_masks[0] = runtime.raw_bars[0];
	TEST_CHECK(!pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(runtime.bar_probed_mask == BIT(0) && runtime.bar_valid_mask == 0);

	TEST_CHECK(pci_probe_test_reset_function(&function, &runtime));
	function.header_type = PCI_HEADER_TYPE_NORMAL;
	runtime.raw_bars[0] = 0x10000000;
	const uint32_t io_size_mask[] = {0xfffff001};
	pci_probe_test_configure_function(&runtime, PCI_COMMAND_MEMORY_SPACE,
		io_size_mask,
		TEST_ARRAY_SIZE(io_size_mask));
	/* The address mask encodes 4 KiB, but the response incorrectly says I/O. */
	pci_probe_state.size_masks[0] = 0xfffff001;
	TEST_CHECK(!pci_function_query_bar_info(&identity, 0, &info));
	TEST_CHECK(runtime.bar_probed_mask == BIT(0) && runtime.bar_valid_mask == 0);
	pci_probe_set_test_backend(NULL);

	TEST_CHECK(pci_quiesce_unit());
	return true;
}
