#include <acpi/dmar.h>

#include <acpi/table.h>

#include <kernel/io.h>
#include <kernel/log.h>
#include <kernel/paging.h>
#include <kernel/vtd.h>

#include <utils/memutils.h>

#define ACPI_HEADER_SIZE 36U
#define DMAR_HEADER_SIZE 48U
#define DMAR_ENTRY_HEADER_SIZE 4U
#define DMAR_DRHD_SIZE 16U
#define DMAR_RMRR_SIZE 24U
#define DMAR_SCOPE_HEADER_SIZE 6U

#define DMAR_ENTRY_DRHD 0U
#define DMAR_ENTRY_RMRR 1U
#define DMAR_DRHD_INCLUDE_ALL BIT(0)
#define DMAR_HEADER_FLAG_MASK (BIT(0) | BIT(1) | BIT(2))

#define VTD_REG_VERSION 0x00U
#define VTD_REG_CAPABILITY 0x08U
#define VTD_REG_EXTENDED_CAPABILITY 0x10U
#define VTD_REG_GLOBAL_STATUS 0x1cU
#define VTD_GLOBAL_STATUS_TRANSLATION_ENABLED BIT(31)

static dmar_topology_t runtime_topology;
static dmar_capability_snapshot_t runtime_capabilities;
static dmar_runtime_state_t runtime_state = DMAR_RUNTIME_ABSENT;
static uint64_t next_proof_generation;

static uint16_t read_le16(const uint8_t *p) {
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
		| ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t *p) {
	return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static bool bytes_zero(const uint8_t *p, size_t length) {
	for(size_t i = 0; i < length; i++)
		if(p[i] != 0) return false;
	return true;
}

static bool checksum_valid(const uint8_t *p, size_t length) {
	uint8_t sum = 0;
	for(size_t i = 0; i < length; i++) sum += p[i];
	return sum == 0;
}

static int parse_scopes(const uint8_t *bytes, size_t length,
		dmar_scope_t *scopes, uint8_t *scope_count, bool pci_scopes_only,
		bool *proof_supported) {
	size_t offset = 0;
	while(offset < length) {
		if(length - offset < DMAR_SCOPE_HEADER_SIZE) return -EINVAL;
		const uint8_t *raw = bytes + offset;
		uint8_t scope_length = raw[1];
		if(scope_length < DMAR_SCOPE_HEADER_SIZE || scope_length > length - offset
				|| ((scope_length - DMAR_SCOPE_HEADER_SIZE) & 1U) != 0)
			return -EINVAL;
		if(raw[3] != 0) return -EINVAL;
		if(raw[2] != 0) *proof_supported = false;
		size_t step_count = (scope_length - DMAR_SCOPE_HEADER_SIZE) / 2;
		if(step_count == 0 || step_count > DMAR_MAX_SCOPE_STEPS)
			return -EINVAL;
		if(*scope_count == DMAR_MAX_SCOPES) return -EOVERFLOW;

		dmar_scope_t *scope = &scopes[(*scope_count)++];
		scope->type = raw[0];
		scope->enumeration_id = raw[4];
		scope->start_bus = raw[5];
		scope->step_count = (uint8_t)step_count;
		for(size_t i = 0; i < step_count; i++) {
			uint8_t device = raw[DMAR_SCOPE_HEADER_SIZE + i * 2];
			uint8_t function = raw[DMAR_SCOPE_HEADER_SIZE + i * 2 + 1];
			if(device > 31 || function > 7) return -EINVAL;
			scope->steps[i] = (pci_topology_resolve_step_t) {
				.device = device,
				.function = function,
			};
		}
		if(scope->type == DMAR_SCOPE_PCI_ENDPOINT
				|| scope->type == DMAR_SCOPE_PCI_BRIDGE) {
			if(scope->enumeration_id != 0)
				return -EINVAL;
		} else if(scope->type != DMAR_SCOPE_IOAPIC
				&& scope->type != DMAR_SCOPE_MSI_HPET)
			*proof_supported = false;
		else if(pci_scopes_only)
			*proof_supported = false;
		offset += scope_length;
	}
	return 0;
}

static int parse_drhd(const uint8_t *raw, uint16_t length,
		dmar_topology_t *topology) {
	if(length < DMAR_DRHD_SIZE) return -EINVAL;
	if(topology->drhd_count == DMAR_MAX_DRHDS) return -EOVERFLOW;
	if((raw[4] & ~DMAR_DRHD_INCLUDE_ALL) != 0 || raw[5] != 0)
		return -EINVAL;
	uint16_t segment = read_le16(raw + 6);
	uint64_t register_base = read_le64(raw + 8);
	uint64_t address_limit = (UINT64_C(1) << topology->host_address_width) - 1;
	if(register_base == 0 || (register_base & 0xfffU) != 0
			|| register_base > address_limit - 0xfffU)
		return -EINVAL;
	for(size_t i = 0; i < topology->drhd_count; i++) {
		const dmar_drhd_t *other = &topology->drhds[i];
		if(other->register_base == register_base) return -EEXIST;
		if((raw[4] & DMAR_DRHD_INCLUDE_ALL) && other->include_all
				&& other->segment == segment)
			return -EEXIST;
	}

	dmar_drhd_t *drhd = &topology->drhds[topology->drhd_count++];
	drhd->segment = segment;
	drhd->register_base = register_base;
	drhd->include_all = (raw[4] & DMAR_DRHD_INCLUDE_ALL) != 0;
	return parse_scopes(raw + DMAR_DRHD_SIZE, length - DMAR_DRHD_SIZE,
		drhd->scopes, &drhd->scope_count, false,
		&topology->proof_supported);
}

static int parse_rmrr(const uint8_t *raw, uint16_t length,
		dmar_topology_t *topology) {
	if(length < DMAR_RMRR_SIZE) return -EINVAL;
	if(topology->rmrr_count == DMAR_MAX_RMRRS) return -EOVERFLOW;
	if(!bytes_zero(raw + 4, 2)) return -EINVAL;
	uint64_t base = read_le64(raw + 8);
	uint64_t limit = read_le64(raw + 16);
	uint64_t address_limit = (UINT64_C(1) << topology->host_address_width) - 1;
	if(base == 0 || (base & 0xfffU) != 0 || limit < base
			|| (limit & 0xfffU) != 0xfffU || limit > address_limit)
		return -EINVAL;

	dmar_rmrr_t *rmrr = &topology->rmrrs[topology->rmrr_count++];
	rmrr->segment = read_le16(raw + 6);
	rmrr->base = base;
	rmrr->limit = limit;
	int ret = parse_scopes(raw + DMAR_RMRR_SIZE, length - DMAR_RMRR_SIZE,
		rmrr->scopes, &rmrr->scope_count, true,
		&topology->proof_supported);
	if(ret != 0) return ret;
	return rmrr->scope_count == 0 ? -EINVAL : 0;
}

int dmar_parse(const void *table, size_t mapped_size,
		dmar_topology_t *topology) {
	if(!table || !topology || mapped_size < DMAR_HEADER_SIZE) return -EINVAL;
	const uint8_t *bytes = table;
	memset(topology, 0, sizeof(*topology));
	if(memcmp(bytes, "DMAR", 4) != 0) return -EINVAL;
	uint32_t table_length = read_le32(bytes + 4);
	if(table_length < DMAR_HEADER_SIZE || table_length > mapped_size
			|| !checksum_valid(bytes, table_length))
		return -EINVAL;
	uint8_t haw_field = bytes[ACPI_HEADER_SIZE];
	uint8_t host_address_width = haw_field + 1;
	if(host_address_width < 32 || host_address_width > 52
			|| (bytes[ACPI_HEADER_SIZE + 1]
			& ~DMAR_HEADER_FLAG_MASK) != 0
			|| !bytes_zero(bytes + ACPI_HEADER_SIZE + 2, 10))
		return -EINVAL;
	topology->host_address_width = host_address_width;
	topology->flags = bytes[ACPI_HEADER_SIZE + 1];
	topology->proof_supported = true;

	size_t offset = DMAR_HEADER_SIZE;
	while(offset < table_length) {
		if(table_length - offset < DMAR_ENTRY_HEADER_SIZE) return -EINVAL;
		if(topology->entry_count == DMAR_MAX_ENTRIES) return -EOVERFLOW;
		const uint8_t *raw = bytes + offset;
		uint16_t type = read_le16(raw);
		uint16_t length = read_le16(raw + 2);
		if(length < DMAR_ENTRY_HEADER_SIZE || length > table_length - offset)
			return -EINVAL;
		int ret = 0;
		if(type == DMAR_ENTRY_DRHD) ret = parse_drhd(raw, length, topology);
		else if(type == DMAR_ENTRY_RMRR) ret = parse_rmrr(raw, length, topology);
		else topology->proof_supported = false;
		if(ret != 0) return ret;
		topology->entry_count++;
		offset += length;
	}
	if(topology->drhd_count == 0) return -EINVAL;
	if(next_proof_generation == UINT64_MAX) return -EOVERFLOW;
	topology->proof_generation = ++next_proof_generation;
	return 0;
}

static int scope_matches(const dmar_scope_t *scope,
		const pci_topology_snapshot_t *pci, const pci_function_fact_t *target) {
	if(scope->type != DMAR_SCOPE_PCI_ENDPOINT
			&& scope->type != DMAR_SCOPE_PCI_BRIDGE)
		return 0;
	const pci_function_fact_t *resolved = NULL;
	int ret = pci_topology_resolve_by_steps(pci, target->location.segment,
		scope->start_bus,
		scope->steps, scope->step_count, scope->type == DMAR_SCOPE_PCI_BRIDGE,
		&resolved);
	if(ret == -ENODEV) return 0;
	if(ret != 0) return ret;
	if(scope->type == DMAR_SCOPE_PCI_BRIDGE)
		return pci_function_location_equal(&resolved->location, &target->location)
			|| pci_topology_is_descendant_of(pci, target, resolved);
	return pci_function_location_equal(&resolved->location, &target->location);
}

int dmar_resolve_requester(const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci, const pci_function_fact_t *target,
		dmar_requester_proof_t *proof) {
	if(!topology || !pci || !target || !proof || topology->proof_generation == 0
			|| !topology->proof_supported || topology->drhd_count == 0
			|| topology->drhd_count > DMAR_MAX_DRHDS
			|| topology->rmrr_count > DMAR_MAX_RMRRS
			|| topology->entry_count > DMAR_MAX_ENTRIES)
		return -EINVAL;
	int ret = pci_topology_validate(pci);
	if(ret != 0) return ret;
	pci_function_identity_t target_identity =
		pci_function_identity_from_fact(target);
	const pci_function_fact_t *current_target = NULL;
	ret = pci_topology_resolve_identity(pci, &target_identity, &current_target);
	if(ret != 0) return ret == -ENODEV ? -ESTALE : ret;
	target = current_target;
	uint16_t requester_id;
	if(!pci_requester_id_checked(target->location.bus, target->location.device,
			target->location.function,
			&requester_id))
		return -EINVAL;

	const dmar_drhd_t *explicit_owner = NULL;
	const dmar_drhd_t *include_all = NULL;
	for(size_t i = 0; i < topology->drhd_count; i++) {
		const dmar_drhd_t *drhd = &topology->drhds[i];
		if(drhd->scope_count > DMAR_MAX_SCOPES) return -EINVAL;
		if(drhd->segment != target->location.segment) continue;
		if(drhd->include_all) {
			if(include_all) return -EEXIST;
			include_all = drhd;
		}
		for(size_t j = 0; j < drhd->scope_count; j++) {
			ret = scope_matches(&drhd->scopes[j], pci, target);
			if(ret < 0) return ret;
			if(ret == 0) continue;
			if(explicit_owner && explicit_owner != drhd) return -EEXIST;
			explicit_owner = drhd;
		}
	}
	const dmar_drhd_t *owner = explicit_owner ? explicit_owner : include_all;
	if(!owner) return -ENODEV;

	for(size_t i = 0; i < topology->rmrr_count; i++) {
		const dmar_rmrr_t *rmrr = &topology->rmrrs[i];
		if(rmrr->scope_count > DMAR_MAX_SCOPES) return -EINVAL;
		if(rmrr->segment != target->location.segment) continue;
		for(size_t j = 0; j < rmrr->scope_count; j++) {
			ret = scope_matches(&rmrr->scopes[j], pci, target);
			if(ret < 0) return ret;
			if(ret != 0) return -EPERM;
		}
	}

	*proof = (dmar_requester_proof_t) {
		.dmar_generation = topology->proof_generation,
		.function = pci_function_identity_from_fact(target),
		.drhd_register_base = owner->register_base,
		.requester_id = requester_id,
		.explicit_scope = explicit_owner != NULL,
		.direct_root_endpoint = target->location.bus == 0
			&& !target->has_parent_bridge
			&& PCI_HEADER_TYPE(target->header_type) == PCI_HEADER_TYPE_NORMAL,
	};
	return 0;
}

int dmar_ahci_d2_binding(const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci, const pci_function_fact_t *target,
		device_discovery_private_binding_t *binding) {
	if(!pci || !target || !binding)
		return -EINVAL;
	pci_function_identity_t identity = pci_function_identity_from_fact(target);
	const pci_function_fact_t *current_target = NULL;
	int ret = pci_topology_resolve_identity(pci, &identity, &current_target);
	if(ret != 0)
		return ret == -ENODEV ? -ESTALE : ret;
	target = current_target;
	if(target->location.segment != 0
			|| target->location.bus != 0 || target->location.device != 4
			|| target->location.function != 0
			|| target->vendor_id != 0x8086 || target->device_id != 0x2922
			|| target->class_code != 0x01 || target->subclass != 0x06
			|| target->prog_if != 0x01
			|| PCI_HEADER_TYPE(target->header_type) != PCI_HEADER_TYPE_NORMAL
			|| PCI_HEADER_TYPE_IS_MULTIFN(target->header_type)
			|| pci_topology_has_sibling_function(pci, target))
		return -ENODEV;
	dmar_requester_proof_t proof;
	ret = dmar_resolve_requester(topology, pci, target, &proof);
	if(ret != 0) return ret;
	if(proof.requester_id != 0x0020 || !proof.direct_root_endpoint)
		return -EPERM;
	*binding = (device_discovery_private_binding_t) {
		.group_generation = proof.dmar_generation,
		.flags = DEVICE_DISCOVERY_PRIVATE_PCI_BINDING
			| DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON,
		.segment = proof.function.location.segment,
		.requester_id = proof.requester_id,
		.group_member_count = 1,
		.bus = proof.function.location.bus,
		.device = proof.function.location.device,
		.function = proof.function.location.function,
	};
	return 0;
}

int dmar_discover_capabilities(const dmar_topology_t *topology,
		dmar_register_read_t read_register, void *context,
		dmar_capability_snapshot_t *snapshot) {
	if(!topology || !read_register || !snapshot
			|| topology->proof_generation == 0 || topology->drhd_count == 0
			|| topology->drhd_count > DMAR_MAX_DRHDS
			|| !topology->proof_supported)
		return -EINVAL;
	dmar_capability_snapshot_t discovered = {
		.topology_generation = topology->proof_generation,
		.drhd_count = topology->drhd_count,
	};
	for(size_t i = 0; i < topology->drhd_count; i++) {
		const dmar_drhd_t *drhd = &topology->drhds[i];
		dmar_drhd_capability_t *capability = &discovered.drhds[i];
		uint64_t value;
		capability->segment = drhd->segment;
		capability->register_base = drhd->register_base;
		int ret = read_register(context, drhd->register_base,
			VTD_REG_VERSION, 4, &value);
		if(ret != 0) return ret;
		capability->version = (uint32_t)value;
		ret = read_register(context, drhd->register_base,
			VTD_REG_CAPABILITY, 8, &value);
		if(ret != 0) return ret;
		capability->capability = value;
		ret = read_register(context, drhd->register_base,
			VTD_REG_EXTENDED_CAPABILITY, 8, &value);
		if(ret != 0) return ret;
		capability->extended_capability = value;
		ret = read_register(context, drhd->register_base,
			VTD_REG_GLOBAL_STATUS, 4, &value);
		if(ret != 0) return ret;
		capability->global_status = (uint32_t)value;
		if(capability->global_status & VTD_GLOBAL_STATUS_TRANSLATION_ENABLED)
			return -EBUSY;
	}
	*snapshot = discovered;
	return 0;
}

int dmar_map_register_windows(const dmar_topology_t *topology,
		const uint32_t *byte_lengths, dmar_register_map_t map_register,
		void *context, dmar_register_windows_t *windows) {
	if(!topology || !map_register || !windows || topology->drhd_count == 0
			|| topology->drhd_count > DMAR_MAX_DRHDS)
		return -EINVAL;
	dmar_register_windows_t mapped = {.count = topology->drhd_count};
	for(size_t i = 0; i < topology->drhd_count; ++i) {
		uint32_t byte_length = byte_lengths ? byte_lengths[i] : MEM_4K;
		if(byte_length == 0 || (byte_length & MEM_4KMASK)
				|| topology->drhds[i].register_base > UINTPTR_MAX)
			return -EINVAL;
		uintptr_t virtual_start;
		int ret = map_register(context,
			(uintptr_t)topology->drhds[i].register_base,
			byte_length, &virtual_start);
		if(ret != 0) return ret;
		if(!virtual_start) return -EFAULT;
		mapped.units[i] = (dmar_register_window_t) {
			.physical_start = topology->drhds[i].register_base,
			.virtual_start = virtual_start,
			.byte_length = byte_length,
		};
	}
	*windows = mapped;
	return 0;
}

int dmar_read_register_windows(void *context, uint64_t register_base,
		uint32_t offset, uint8_t width, uint64_t *value) {
	dmar_register_windows_t *windows = context;
	if(!windows || !value || (width != 4 && width != 8)) return -EINVAL;
	for(size_t i = 0; i < windows->count; ++i) {
		const dmar_register_window_t *window = &windows->units[i];
		if(window->physical_start != register_base) continue;
		if(offset > window->byte_length || width > window->byte_length - offset)
			return -ERANGE;
		if(width == 4) *value = mmio_read32(window->virtual_start, offset);
		else *value = mmio_read64(window->virtual_start, offset);
		return 0;
	}
	return -ENODEV;
}

#ifndef ZERO_HOST_TEST
static dmar_register_windows_t runtime_register_windows;

static int runtime_map_register(void *context, uintptr_t physical_start,
		size_t byte_length, uintptr_t *virtual_start) {
	(void)context;
	return paging_direct_map_set_uc(physical_start, byte_length, virtual_start);
}
#endif

void dmar_runtime_capture(void) {
	vtd_runtime_plan_invalidate();
	memset(&runtime_topology, 0, sizeof(runtime_topology));
	memset(&runtime_capabilities, 0, sizeof(runtime_capabilities));
	runtime_state = DMAR_RUNTIME_ABSENT;
	const void *table;
	size_t table_length;
	int ret = acpi_table_find("DMAR", &table, &table_length);
	if(ret != 0) {
		printk("dmar: no DMAR table ret=%d\n", ret);
		return;
	}
	const uint8_t *bytes = table;
	size_t mapped_size = table_length;
	if(!bytes || mapped_size < DMAR_HEADER_SIZE) {
		printk("dmar: table too small length=%u\n", (unsigned)table_length);
		runtime_state = DMAR_RUNTIME_TOPOLOGY_REJECTED;
		return;
	}
	ret = dmar_parse(bytes, mapped_size, &runtime_topology);
	if(ret != 0) {
		printk("dmar: parse failed ret=%d length=%u\n", ret,
			(unsigned)table_length);
		runtime_state = DMAR_RUNTIME_TOPOLOGY_REJECTED;
		return;
	}
	if(!runtime_topology.proof_supported) {
		printk("dmar: unsupported entries entries=%u drhds=%u rmrrs=%u\n",
			(unsigned)runtime_topology.entry_count,
			(unsigned)runtime_topology.drhd_count,
			(unsigned)runtime_topology.rmrr_count);
		runtime_state = DMAR_RUNTIME_TOPOLOGY_REJECTED;
		return;
	}
	runtime_state = DMAR_RUNTIME_TOPOLOGY_ONLY;
}

/*
 * 在启动期建立 capability snapshot 与 activation plan。
 * 不消费 PCI 拓扑：requester 审计已移到设备认领时刻（A2）。
 */
void dmar_runtime_prepare(void) {
	if(runtime_state != DMAR_RUNTIME_TOPOLOGY_ONLY) {
		printk("dmar: prepare skipped state=%d\n", (int)runtime_state);
		return;
	}
#ifndef ZERO_HOST_TEST
	memset(&runtime_register_windows, 0, sizeof(runtime_register_windows));
	int ret = dmar_map_register_windows(&runtime_topology, NULL,
			runtime_map_register, NULL, &runtime_register_windows);
	if(ret != 0)
		printk("dmar: map register windows failed ret=%d\n", ret);
	else {
		ret = dmar_discover_capabilities(&runtime_topology,
				dmar_read_register_windows, &runtime_register_windows,
				&runtime_capabilities);
		if(ret != 0)
			printk("dmar: capability discovery failed ret=%d units=%u\n",
				ret, (unsigned)runtime_topology.drhd_count);
	}
	if(ret != 0) {
		memset(&runtime_capabilities, 0, sizeof(runtime_capabilities));
		memset(&runtime_register_windows, 0, sizeof(runtime_register_windows));
		vtd_runtime_plan_invalidate();
		runtime_state = DMAR_RUNTIME_CAPABILITY_REJECTED;
		return;
	}
	runtime_state = DMAR_RUNTIME_CAPABILITY_ONLY;
	vtd_runtime_plan(&runtime_topology, &runtime_capabilities, NULL);
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(plan) {
		uint32_t lengths[DMAR_MAX_DRHDS] = {0};
		for(size_t i = 0; i < plan->unit_count; ++i)
			lengths[i] = plan->units[i].required_register_bytes;
		if(dmar_map_register_windows(&runtime_topology, lengths,
				runtime_map_register, NULL, &runtime_register_windows) != 0) {
			printk("dmar: plan-sized register mapping failed\n");
			memset(&runtime_capabilities, 0, sizeof(runtime_capabilities));
			memset(&runtime_register_windows, 0, sizeof(runtime_register_windows));
			vtd_runtime_plan_invalidate();
			runtime_state = DMAR_RUNTIME_CAPABILITY_REJECTED;
		}
	} else {
		printk("vtd: activation plan rejected state=%d drhds=%u rmrrs=%u\n",
			(int)vtd_runtime_plan_state(),
			(unsigned)runtime_topology.drhd_count,
			(unsigned)runtime_topology.rmrr_count);
	}
#endif
}

dmar_runtime_state_t dmar_runtime_state(void) {
	return runtime_state;
}

const dmar_topology_t *dmar_runtime_topology(void) {
	return (runtime_state == DMAR_RUNTIME_TOPOLOGY_ONLY
			|| runtime_state == DMAR_RUNTIME_CAPABILITY_ONLY)
		? &runtime_topology : NULL;
}

const dmar_capability_snapshot_t *dmar_runtime_capabilities(void) {
	return runtime_state == DMAR_RUNTIME_CAPABILITY_ONLY
		? &runtime_capabilities : NULL;
}

const dmar_register_windows_t *dmar_runtime_register_windows(void) {
#ifdef ZERO_HOST_TEST
	return NULL;
#else
	return runtime_state == DMAR_RUNTIME_CAPABILITY_ONLY
		? &runtime_register_windows : NULL;
#endif
}
