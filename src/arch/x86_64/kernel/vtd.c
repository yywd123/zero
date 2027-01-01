#include <kernel/vtd.h>
#include <kernel/vtd_allowing_runtime.h>
#include <kernel/vtd_boot_rmrr.h>

#include <kernel/log.h>

#ifndef ZERO_HOST_TEST
#define VTD_PLAN_DIAG(...) printk(__VA_ARGS__)
#else
#define VTD_PLAN_DIAG(...) ((void)0)
#endif

#include <kernel/cache.h>
#include <kernel/clocksource.h>
#include <kernel/diagnostic_record.h>
#include <kernel/external_vector.h>
#include <kernel/io.h>
#include <kernel/intr.h>
#include <kernel/apic.h>
#include <drv/pci.h>

#include <mm/buddy.h>
#include <mm/pmem.h>
#include <mm/vmem.h>

#include <utils/memutils.h>
#include <utils/lock.h>
#include <utils/atomic.h>
#include <kernel/panic.h>

#define VTD_CAP_ND_MASK UINT64_C(0x7)
#define VTD_CAP_RWBF BIT(4)
#define VTD_CAP_CM BIT(7)
#define VTD_CAP_SAGAW_SHIFT 8U
#define VTD_CAP_SAGAW_MASK UINT64_C(0x1f)
#define VTD_CAP_MGAW_SHIFT 16U
#define VTD_CAP_MGAW_MASK UINT64_C(0x3f)
#define VTD_CAP_FRO_SHIFT 24U
#define VTD_CAP_FRO_MASK UINT64_C(0x3ff)
#define VTD_CAP_PSI BIT(39)
#define VTD_CAP_NFR_SHIFT 40U
#define VTD_CAP_NFR_MASK UINT64_C(0xff)

#define VTD_ECAP_C BIT(0)
#define VTD_ECAP_QI BIT(1)
#define VTD_ECAP_IRO_SHIFT 8U
#define VTD_ECAP_IRO_MASK UINT64_C(0x3ff)

#define VTD_FIXED_REGISTER_BYTES 0x48U
#define VTD_IOTLB_REGISTER_BYTES 0x10U
#define VTD_FAULT_RECORD_BYTES 0x10U
#define VTD_ROOT_PRESENT BIT(0)
#define VTD_CONTEXT_PRESENT BIT(0)
#define VTD_CONTEXT_DOMAIN_SHIFT 8U
#define VTD_REG_GLOBAL_COMMAND 0x18U
#define VTD_REG_GLOBAL_STATUS 0x1cU
#define VTD_REG_ROOT_TABLE_ADDRESS 0x20U
#define VTD_REG_CONTEXT_COMMAND 0x28U
#define VTD_REG_FAULT_STATUS 0x34U
#define VTD_REG_FAULT_EVENT_CONTROL 0x38U
#define VTD_REG_FAULT_EVENT_DATA 0x3cU
#define VTD_REG_FAULT_EVENT_ADDRESS 0x40U
#define VTD_REG_FAULT_EVENT_UPPER_ADDRESS 0x44U
#define VTD_GLOBAL_COMMAND_TE BIT(31)
#define VTD_GLOBAL_COMMAND_SRTP BIT(30)
#define VTD_GLOBAL_COMMAND_WBF BIT(27)
#define VTD_GLOBAL_STATUS_TE BIT(31)
#define VTD_GLOBAL_STATUS_RTPS BIT(30)
#define VTD_GLOBAL_STATUS_WBFS BIT(27)
#define VTD_CONTEXT_COMMAND_ICC BIT(63)
#define VTD_CONTEXT_COMMAND_GLOBAL (UINT64_C(1) << 61)
#define VTD_CONTEXT_ACTUAL_GRANULARITY_MASK (UINT64_C(3) << 59)
#define VTD_CONTEXT_ACTUAL_GRANULARITY_GLOBAL (UINT64_C(1) << 59)
#define VTD_IOTLB_IVT BIT(63)
#define VTD_IOTLB_GLOBAL (UINT64_C(1) << 60)
#define VTD_IOTLB_ACTUAL_GRANULARITY_MASK (UINT64_C(3) << 57)
#define VTD_IOTLB_ACTUAL_GRANULARITY_GLOBAL (UINT64_C(1) << 57)
#define VTD_POLL_TIMEOUT_NS UINT64_C(100000000)
#define VTD_POLL_MAX_ITERATIONS UINT64_C(1000000)
#define VTD_DIAGNOSTIC_FLAGS (DIAGNOSTIC_RECORD_FLAG_PERCPU_UNAVAILABLE \
	| DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE)
#define VTD_FAULT_STATUS_W1C_MASK VTD_FAULT_STATUS_PFO
#define VTD_REGISTER_IOTLB_COMMAND_OFFSET(profile) \
	((profile)->iotlb_register_offset + 8U)

static vtd_activation_plan_t runtime_plan;
static vtd_plan_state_t runtime_plan_state;
static vtd_activation_authority_t runtime_authority;

static void vtd_activation_receipt_writer_lock(
		vtd_activation_authority_t *authority) {
	uint32_t expected = 0;
	while(!atomic_compare_exchange_weak(&authority->receipt_writer, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		expected = 0;
		asm volatile("pause");
	}
}

static void vtd_activation_receipt_writer_unlock(
		vtd_activation_authority_t *authority) {
	atomic_store(&authority->receipt_writer, 0, ATOMIC_RELEASE);
}

static void vtd_activation_receipt_copy_to_authority(
		vtd_activation_authority_t *authority,
		const vtd_activation_receipt_t *receipt) {
	const uint8_t *source = (const uint8_t *)receipt;
	uint8_t *destination = (uint8_t *)&authority->receipt;
	for(size_t i = 0; i < sizeof(*receipt); ++i)
		atomic_store(&destination[i], source[i], ATOMIC_RELAXED);
}

static void vtd_activation_receipt_publish(
		vtd_activation_authority_t *authority,
		const vtd_activation_receipt_t *receipt) {
	vtd_activation_receipt_writer_lock(authority);
	if(vtd_activation_authority_state(authority) == VTD_RUNTIME_FATAL_STOP) {
		vtd_activation_receipt_writer_unlock(authority);
		return;
	}
	atomic_fetch_add(&authority->receipt_sequence, 1, ATOMIC_ACQ_REL);
	vtd_activation_receipt_copy_to_authority(authority, receipt);
	atomic_fetch_add(&authority->receipt_sequence, 1, ATOMIC_RELEASE);
	vtd_activation_receipt_writer_unlock(authority);
}

static void vtd_activation_state_publish(vtd_activation_authority_t *authority,
		vtd_runtime_state_t state, const vtd_activation_receipt_t *receipt) {
	vtd_activation_receipt_writer_lock(authority);
	if(vtd_activation_authority_state(authority) == VTD_RUNTIME_FATAL_STOP
			&& state != VTD_RUNTIME_FATAL_STOP) {
		vtd_activation_receipt_writer_unlock(authority);
		return;
	}
	atomic_fetch_add(&authority->receipt_sequence, 1, ATOMIC_ACQ_REL);
	vtd_activation_receipt_copy_to_authority(authority, receipt);
	atomic_fetch_add(&authority->receipt_sequence, 1, ATOMIC_RELEASE);
	atomic_store(&authority->state, state, ATOMIC_RELEASE);
	vtd_activation_receipt_writer_unlock(authority);
}

void vtd_activation_authority_init(vtd_activation_authority_t *authority,
		const vtd_activation_plan_t *plan) {
	if(!authority) return;
	memset(authority, 0, sizeof(*authority));
	vtd_activation_receipt_t receipt = {
		.topology_generation = plan ? plan->topology_generation : 0,
		.unit_count = plan ? plan->unit_count : 0,
	};
	authority->receipt = receipt;
	atomic_store(&authority->state,
		plan ? VTD_RUNTIME_PLAN_READY : VTD_RUNTIME_UNAVAILABLE,
		ATOMIC_RELEASE);
}

int vtd_activation_authority_begin(vtd_activation_authority_t *authority) {
	if(!authority) return -EINVAL;
	uint32_t expected = VTD_RUNTIME_PLAN_READY;
	return atomic_compare_exchange_strong(&authority->state, &expected,
		VTD_RUNTIME_PREPARING, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE) ? 0 : -EBUSY;
}

vtd_runtime_state_t vtd_activation_authority_state(
		const vtd_activation_authority_t *authority) {
	return authority ? atomic_load(&authority->state, ATOMIC_ACQUIRE)
		: VTD_RUNTIME_UNAVAILABLE;
}

int vtd_activation_authority_receipt_read(
		const vtd_activation_authority_t *authority,
		vtd_activation_receipt_t *receipt) {
	if(!authority || !receipt) return -EINVAL;
	for(size_t attempt = 0; attempt < 64; ++attempt) {
		uint64_t before = atomic_load(&authority->receipt_sequence,
			ATOMIC_ACQUIRE);
		if(before & 1) continue;
		vtd_activation_receipt_t snapshot;
		const uint8_t *source = (const uint8_t *)&authority->receipt;
		uint8_t *destination = (uint8_t *)&snapshot;
		for(size_t i = 0; i < sizeof(snapshot); ++i)
			destination[i] = atomic_load(&source[i], ATOMIC_RELAXED);
		uint64_t after = atomic_load(&authority->receipt_sequence,
			ATOMIC_ACQUIRE);
		if(before == after && !(after & 1)) {
			*receipt = snapshot;
			return 0;
		}
	}
	return -EAGAIN;
}

static bool vtd_activation_claim_fatal(vtd_activation_authority_t *authority,
		vtd_activation_receipt_t *receipt, int error) {
	uint32_t expected = 0;
	if(!atomic_compare_exchange_strong(&authority->fatal_claim, &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return false;
	receipt->first_error = error;
	receipt->quarantine_required = true;
	vtd_activation_state_publish(authority, VTD_RUNTIME_FATAL_STOP, receipt);
	return true;
}

static int vtd_activation_fail(vtd_activation_authority_t *authority,
		vtd_activation_receipt_t *receipt, int error) {
	vtd_runtime_state_t state = vtd_activation_authority_state(authority);
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_FAILED, error,
		VTD_DIAGNOSTIC_FLAGS, state, receipt->fault_ready_mask,
		receipt->root_committed_mask, receipt->translation_enabled_mask);
	if(state >= VTD_RUNTIME_FAULT_COMMITTED
			&& state <= VTD_RUNTIME_ACTIVE) {
		vtd_activation_claim_fatal(authority, receipt, error);
		return error;
	}
	receipt->first_error = error;
	vtd_activation_state_publish(authority, VTD_RUNTIME_FAILED_PRE_ROOT, receipt);
	return error;
}

static int vtd_register_window(const vtd_register_window_io_t *io,
		size_t unit, uint32_t offset, uint8_t width) {
	if(!io || !io->plan || !io->windows || unit >= io->plan->unit_count
			|| unit >= io->windows->count || (width != 4 && width != 8))
		return -EINVAL;
	int ret = vtd_register_windows_validate(io->plan, io->windows);
	if(ret != 0) return ret;
	const vtd_unit_profile_t *profile = &io->plan->units[unit];
	if(offset > profile->required_register_bytes
			|| width > profile->required_register_bytes - offset)
		return -ERANGE;
	return 0;
}

int vtd_register_windows_validate(const vtd_activation_plan_t *plan,
		const dmar_register_windows_t *windows) {
	if(!plan || !windows || plan->unit_count == 0
			|| plan->unit_count > DMAR_MAX_DRHDS
			|| windows->count != plan->unit_count)
		return -EINVAL;
	for(size_t i = 0; i < plan->unit_count; i++) {
		const vtd_unit_profile_t *profile = &plan->units[i];
		const dmar_register_window_t *window = &windows->units[i];
		if(window->physical_start != profile->register_base
				|| window->virtual_start == 0
				|| window->byte_length < profile->required_register_bytes)
			return -EINVAL;
		if(window->physical_start > UINT64_MAX - window->byte_length)
			return -EOVERFLOW;
		if(window->virtual_start > UINTPTR_MAX - window->byte_length)
			return -EOVERFLOW;
		uint64_t end = window->physical_start + window->byte_length;
		for(size_t j = 0; j < i; j++) {
			const dmar_register_window_t *other = &windows->units[j];
			uint64_t other_end = other->physical_start + other->byte_length;
			if(window->physical_start < other_end
					&& other->physical_start < end)
				return -EEXIST;
		}
	}
	return 0;
}

static bool vtd_fault_record_offset(const vtd_unit_profile_t *profile,
		uint32_t offset, bool high_only) {
	uint32_t bytes = (uint32_t)profile->fault_record_count
		* VTD_FAULT_RECORD_BYTES;
	if(offset < profile->fault_record_offset
			|| offset >= profile->fault_record_offset + bytes)
		return false;
	uint32_t relative = offset - profile->fault_record_offset;
	return (relative & 7U) == 0 && (!high_only || (relative & 15U) == 8U);
}

static bool vtd_register_read_allowed(const vtd_unit_profile_t *profile,
		uint32_t offset, uint8_t width) {
	uint32_t iotlb_command = VTD_REGISTER_IOTLB_COMMAND_OFFSET(profile);
	return (width == 4 && (offset == 0x00 || offset == VTD_REG_GLOBAL_COMMAND
		|| offset == 0x1c || offset == VTD_REG_FAULT_STATUS
		|| offset == VTD_REG_FAULT_EVENT_CONTROL
		|| offset == VTD_REG_FAULT_EVENT_DATA
		|| offset == VTD_REG_FAULT_EVENT_ADDRESS
		|| offset == VTD_REG_FAULT_EVENT_UPPER_ADDRESS))
		|| (width == 8 && (offset == 0x08 || offset == 0x10
		|| offset == VTD_REG_ROOT_TABLE_ADDRESS
		|| offset == VTD_REG_CONTEXT_COMMAND
		|| offset == profile->iotlb_register_offset
		|| offset == iotlb_command
		|| vtd_fault_record_offset(profile, offset, false)));
}

static bool vtd_register_write_allowed(const vtd_unit_profile_t *profile,
		uint32_t offset, uint8_t width, uint64_t value) {
	uint32_t iotlb_command = VTD_REGISTER_IOTLB_COMMAND_OFFSET(profile);
	return (width == 4 && (offset == VTD_REG_GLOBAL_COMMAND
		|| (offset == VTD_REG_FAULT_STATUS && value == VTD_FAULT_STATUS_PFO)
		|| offset == VTD_REG_FAULT_EVENT_CONTROL
		|| offset == VTD_REG_FAULT_EVENT_DATA
		|| offset == VTD_REG_FAULT_EVENT_ADDRESS
		|| offset == VTD_REG_FAULT_EVENT_UPPER_ADDRESS))
		|| (width == 8 && (offset == VTD_REG_ROOT_TABLE_ADDRESS
		|| offset == VTD_REG_CONTEXT_COMMAND
		|| offset == profile->iotlb_register_offset
		|| offset == iotlb_command
		|| (vtd_fault_record_offset(profile, offset, true)
			&& value == VTD_LEGACY_FAULT_RECORD_VALID)));
}

static int vtd_register_write(const vtd_register_window_io_t *io,
		size_t unit, uint32_t offset, uint8_t width, uint64_t value) {
	const dmar_register_window_t *window = &io->windows->units[unit];
	if(offset > window->byte_length || width > window->byte_length - offset)
		return -ERANGE;
	if(width == 4) mmio_write32(window->virtual_start, offset, (uint32_t)value);
	else mmio_write64(window->virtual_start, offset, value);
	return 0;
}

int vtd_register_read64(void *private, size_t unit,
		uint32_t offset, uint64_t *value) {
	vtd_register_window_io_t *io = private;
	int ret = vtd_register_window(io, unit, offset, 8);
	if(ret != 0 || !value || !vtd_register_read_allowed(
			&io->plan->units[unit], offset, 8))
		return ret != 0 ? ret : -EPERM;
	return dmar_read_register_windows((void *)io->windows,
		io->plan->units[unit].register_base, offset, 8, value);
}

int vtd_register_write64(void *private, size_t unit,
		uint32_t offset, uint64_t value) {
	vtd_register_window_io_t *io = private;
	int ret = vtd_register_window(io, unit, offset, 8);
	if(ret != 0 || !vtd_register_write_allowed(
			&io->plan->units[unit], offset, 8, value))
		return ret != 0 ? ret : -EPERM;
	return vtd_register_write(io, unit, offset, 8, value);
}

int vtd_register_read32(void *private, size_t unit,
		uint32_t offset, uint32_t *value) {
	vtd_register_window_io_t *io = private;
	int ret = vtd_register_window(io, unit, offset, 4);
	uint64_t raw;
	if(ret != 0 || !value || !vtd_register_read_allowed(
			&io->plan->units[unit], offset, 4))
		return ret != 0 ? ret : -EPERM;
	ret = dmar_read_register_windows((void *)io->windows,
		io->plan->units[unit].register_base, offset, 4, &raw);
	if(ret == 0) *value = (uint32_t)raw;
	return ret;
}

int vtd_register_write32(void *private, size_t unit,
		uint32_t offset, uint32_t value) {
	vtd_register_window_io_t *io = private;
	int ret = vtd_register_window(io, unit, offset, 4);
	if(ret != 0 || !vtd_register_write_allowed(
			&io->plan->units[unit], offset, 4, value))
		return ret != 0 ? ret : -EPERM;
	return vtd_register_write(io, unit, offset, 4, value);
}

int vtd_preflight_requesters(const vtd_activation_plan_t *plan,
		const vtd_pci_command_reader_t *reader, vtd_preflight_receipt_t *receipt) {
	if(!plan || !reader || !reader->read || !receipt
			|| plan->requester_count > PCI_TOPOLOGY_MAX_FUNCTIONS)
		return -EINVAL;
	vtd_preflight_receipt_t result = {
		.requester_count = plan->requester_count,
		.all_requesters_bus_master_disabled = true,
		.all_requesters_readable = true,
	};
	for(size_t i = 0; i < plan->requester_count; ++i) {
		const vtd_requester_plan_t *requester = &plan->requesters[i];
		uint16_t command;
		int ret = reader->read(reader->private,
			requester->function.location.segment,
			requester->function.location.bus,
			requester->function.location.device,
			requester->function.location.function, &command);
		if(ret != 0) {
			result.all_requesters_readable = false;
			*receipt = result;
			return ret;
		}
		result.requester_checked_mask[i / 32] |= UINT32_C(1) << (i % 32);
		if(command & PCI_COMMAND_BUS_MASTER) {
			result.all_requesters_bus_master_disabled = false;
			result.active_requester_count++;
		}
	}
	*receipt = result;
	return 0;
}

int vtd_preflight_registers(const vtd_activation_plan_t *plan,
		const vtd_register32_io_t *register32_io,
		const vtd_register_io_t *register64_io, vtd_preflight_receipt_t *receipt) {
	if(!plan || !register32_io || !register32_io->read32
			|| !register64_io || !register64_io->read64
			|| !receipt || plan->unit_count == 0
			|| plan->unit_count > DMAR_MAX_DRHDS)
		return -EINVAL;
	vtd_preflight_receipt_t result = {
		.requester_count = plan->requester_count,
		.all_register_engines_idle = true,
	};
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t status;
		uint64_t command;
		uint64_t iotlb;
		int ret = register32_io->read32(register32_io->private, unit,
			VTD_REGISTER_GLOBAL_STATUS_OFFSET, &status);
		if(ret != 0) {
			*receipt = result;
			return ret;
		}
		if(status & (VTD_GLOBAL_STATUS_TRANSLATION_ENABLED
				| VTD_GLOBAL_STATUS_QUEUED_INVALIDATION_ENABLED
				| VTD_GLOBAL_STATUS_INTERRUPT_REMAP_ENABLED)) {
			result.all_register_engines_idle = false;
			*receipt = result;
			return -EBUSY;
		}
		ret = register64_io->read64(register64_io->private, unit,
			VTD_REGISTER_CONTEXT_COMMAND_OFFSET, &command);
		if(ret != 0) {
			*receipt = result;
			return ret;
		}
		if(command & VTD_CONTEXT_COMMAND_INVALIDATION_BUSY) {
			result.all_register_engines_idle = false;
			*receipt = result;
			return -EBUSY;
		}
		const vtd_unit_profile_t *profile = &plan->units[unit];
		if(profile->iotlb_register_offset > UINT32_MAX - 8U) {
			*receipt = result;
			return -EOVERFLOW;
		}
		ret = register64_io->read64(register64_io->private, unit,
			VTD_REGISTER_IOTLB_COMMAND_OFFSET(profile), &iotlb);
		if(ret != 0) {
			*receipt = result;
			return ret;
		}
		if(iotlb & VTD_IOTLB_INVALIDATION_BUSY) {
			result.all_register_engines_idle = false;
			*receipt = result;
			return -EBUSY;
		}
		result.unit_checked_mask |= UINT32_C(1) << unit;
	}
	*receipt = result;
	return 0;
}

static int vtd_table_page_allocate(void *private,
		uintptr_t *out_physical, void **out_virtual) {
	(void)private;
	if(!out_physical || !out_virtual) return -EINVAL;
	page_t *page = buddy_alloc_zone(ZONE_DMA32, 0);
	if(!page) return -ENOMEM;
	uintptr_t physical = pmem_paddr_from_page(page);
	if(physical > UINT32_MAX) {
		buddy_free(page);
		return -ERANGE;
	}
	*out_physical = physical;
	*out_virtual = (void *)vmem_higher_half_from_page(page);
	memset(*out_virtual, 0, MEM_4K);
	return 0;
}

static void vtd_table_page_free(void *private,
		uintptr_t physical, void *virtual_address) {
	(void)private;
	(void)virtual_address;
	if(!physical || (physical & MEM_4KMASK)
			|| physical > UINT32_MAX) return;
	buddy_free(pmem_pfn_to_page(physical >> MEM_4KSHIFT));
}

vtd_table_page_allocator_t vtd_table_page_allocator(void) {
	return (vtd_table_page_allocator_t) {
		.allocate = vtd_table_page_allocate,
		.free = vtd_table_page_free,
	};
}

static int range_end(uint32_t offset, uint32_t count, uint32_t element_size,
		uint32_t *end) {
	if(count != 0 && element_size > (UINT32_MAX - offset) / count)
		return -EOVERFLOW;
	*end = offset + count * element_size;
	return 0;
}

/*
 * AGAW 只看 CAP.SAGAW：硬件报告支持的调整后 guest 宽即可用。
 * 实测 Skylake(HD 530/Q270) CAP.SAGAW=0x04(仅 48-bit) 且 MGAW=HAW=39，
 * Linux 同样用 48-bit AGAW 4-level 表；MGAW/HAW 只约束物理输出宽度，不限制表深。
 * 优先 39-bit（3-level，更省表页）。
 */
static int select_agaw(uint64_t capability,
		uint8_t *agaw_bits, uint8_t *levels, uint8_t *context_aw) {
	uint8_t sagaw = (capability >> VTD_CAP_SAGAW_SHIFT)
		& VTD_CAP_SAGAW_MASK;
	if(sagaw & BIT(1)) {
		*agaw_bits = 39;
		*levels = 3;
		*context_aw = 1;
		return 0;
	}
	if(sagaw & BIT(2)) {
		*agaw_bits = 48;
		*levels = 4;
		*context_aw = 2;
		return 0;
	}
	return -ENOTSUP;
}

int vtd_interpret_unit_capability(const dmar_drhd_capability_t *raw,
		uint8_t host_address_width, vtd_unit_profile_t *profile) {
	if(!raw || !profile || raw->version == UINT32_MAX
			|| raw->capability == UINT64_MAX
			|| raw->extended_capability == UINT64_MAX
			|| (raw->global_status & BIT(31)))
		return -EINVAL;
	vtd_unit_profile_t interpreted = {
		.segment = raw->segment,
		.register_base = raw->register_base,
		.version_major = (raw->version >> 4) & 0xf,
		.version_minor = raw->version & 0xf,
		.physical_address_width_bits = host_address_width > 52U
			? 52U : host_address_width,
		.domain_count = UINT32_C(1)
			<< (4 + 2 * (raw->capability & VTD_CAP_ND_MASK)),
		.blocked_domain_id = 1,
		.coherent = (raw->extended_capability & VTD_ECAP_C) != 0,
		.table_writeback_required =
			(raw->extended_capability & VTD_ECAP_C) == 0,
		.caching_mode = (raw->capability & VTD_CAP_CM) != 0,
		.write_buffer_flush_required = (raw->capability & VTD_CAP_RWBF) != 0,
		.queued_invalidation_supported =
			(raw->extended_capability & VTD_ECAP_QI) != 0,
		.page_selective_invalidation_supported =
			(raw->capability & VTD_CAP_PSI) != 0,
		.iotlb_register_offset = ((raw->extended_capability
			>> VTD_ECAP_IRO_SHIFT) & VTD_ECAP_IRO_MASK) * 16,
		.fault_record_offset = ((raw->capability >> VTD_CAP_FRO_SHIFT)
			& VTD_CAP_FRO_MASK) * 16,
		.fault_record_count = ((raw->capability >> VTD_CAP_NFR_SHIFT)
			& VTD_CAP_NFR_MASK) + 1,
	};
	if(interpreted.version_major == 0) return -ENOTSUP;
	int ret = select_agaw(raw->capability,
		&interpreted.selected_agaw_bits, &interpreted.second_level_levels,
		&interpreted.context_aw);
	if(ret != 0) return ret;
	uint32_t iotlb_end;
	uint32_t fault_end;
	ret = range_end(interpreted.iotlb_register_offset, 1,
		VTD_IOTLB_REGISTER_BYTES, &iotlb_end);
	if(ret != 0) return ret;
	ret = range_end(interpreted.fault_record_offset,
		interpreted.fault_record_count, VTD_FAULT_RECORD_BYTES, &fault_end);
	if(ret != 0) return ret;
	uint32_t required = VTD_FIXED_REGISTER_BYTES;
	if(iotlb_end > required) required = iotlb_end;
	if(fault_end > required) required = fault_end;
	if(required > UINT32_MAX - MEM_4KMASK) return -EOVERFLOW;
	required = (required + MEM_4KMASK) & ~MEM_4KMASK;
	if(required == 0 || required > VTD_MAX_REGISTER_BYTES) return -ENOTSUP;
	interpreted.required_register_bytes = required;
	*profile = interpreted;
	return 0;
}

static int capability_index(const dmar_capability_snapshot_t *capabilities,
		const dmar_drhd_t *drhd, size_t *index) {
	for(size_t i = 0; i < capabilities->drhd_count; i++) {
		const dmar_drhd_capability_t *unit = &capabilities->drhds[i];
		if(unit->segment == drhd->segment
				&& unit->register_base == drhd->register_base) {
			*index = i;
			return 0;
		}
	}
	return -ENODEV;
}

static bool vtd_pci_function_is_requester_candidate(
		const pci_function_fact_t *function) {
	return function && !(function->class_code == 0x06
		&& function->subclass == 0x00
		&& PCI_HEADER_TYPE(function->header_type) == PCI_HEADER_TYPE_NORMAL);
}

int vtd_build_activation_plan(const dmar_topology_t *topology,
		const dmar_capability_snapshot_t *capabilities,
		const pci_topology_snapshot_t *pci, vtd_activation_plan_t *plan) {
	if(!topology || !capabilities || !plan
			|| !topology->proof_supported || topology->proof_generation == 0
			|| topology->drhd_count == 0
			|| topology->drhd_count > DMAR_MAX_DRHDS
			|| capabilities->drhd_count > DMAR_MAX_DRHDS
			|| capabilities->topology_generation != topology->proof_generation
			|| capabilities->drhd_count != topology->drhd_count) {
		VTD_PLAN_DIAG("vtd: plan input invalid drhds=%u cap_drhds=%u gen=%u cap_gen=%u supported=%d\n",
			(unsigned)(topology ? topology->drhd_count : 0),
			(unsigned)(capabilities ? capabilities->drhd_count : 0),
			(unsigned)(topology ? topology->proof_generation : 0),
			(unsigned)(capabilities ? capabilities->topology_generation : 0),
			topology ? (int)topology->proof_supported : -1);
		return -EINVAL;
	}
	int ret = 0;
	if(pci) {
		ret = pci_topology_validate(pci);
		if(ret != 0) {
			VTD_PLAN_DIAG("vtd: plan pci validate failed ret=%d\n", ret);
			return ret;
		}
	}
	/*
	 * RMRR 存在不阻止 deny-all：本阶段不给任何 requester 授权，也不 identity-map RMRR；
	 * 覆盖到的 requester 在认领期由 dmar_resolve_requester 返回 -EPERM 拒绝。
	 */
	vtd_activation_plan_t built = {
		.topology_generation = topology->proof_generation,
		.pci_generation = pci ? pci->generation : 0,
		.unit_count = topology->drhd_count,
		.legacy_mode = true,
		.all_units_translation_disabled = true,
		.all_requesters_uniquely_owned = pci != NULL,
		.requester_audit_deferred = pci == NULL,
		.rmrr_absent = topology->rmrr_count == 0,
		.fault_handling_required = true,
		.invalidation_required = true,
	};
	for(size_t i = 0; i < topology->drhd_count; i++) {
		size_t raw_index;
		ret = capability_index(capabilities, &topology->drhds[i], &raw_index);
		if(ret != 0) {
			VTD_PLAN_DIAG("vtd: plan capability index failed unit=%zu ret=%d\n", i, ret);
			return ret;
		}
		const dmar_drhd_capability_t *raw_cap = &capabilities->drhds[raw_index];
		ret = vtd_interpret_unit_capability(raw_cap,
			topology->host_address_width, &built.units[i]);
		if(ret != 0) {
			VTD_PLAN_DIAG("vtd: plan unit %zu interpret failed ret=%d haw=%u ver=%x cap=%llx ecap=%llx gsts=%x\n",
				i, ret, (unsigned)topology->host_address_width,
				(unsigned)raw_cap->version,
				(unsigned long long)raw_cap->capability,
				(unsigned long long)raw_cap->extended_capability,
				(unsigned)raw_cap->global_status);
			return ret;
		}
		if(built.units[i].table_writeback_required
				&& !x86_cache_writeback_available()) {
			VTD_PLAN_DIAG("vtd: plan unit %zu requires table writeback but cache writeback unavailable\n", i);
			return -ENOTSUP;
		}
		built.tables[i] = (vtd_unit_table_plan_t) {
			.blocked_domain_id = built.units[i].blocked_domain_id,
			.selected_agaw_bits = built.units[i].selected_agaw_bits,
			.second_level_levels = built.units[i].second_level_levels,
			.root_page_count = 1,
			.context_page_count = VTD_CONTEXT_TABLE_COUNT,
			.blocked_second_level_page_count = 1,
			.cover_all_requester_ids = true,
			.require_dma32_table_pages = true,
		};
	}
	for(size_t i = 0; pci && i < pci->count; i++) {
		const pci_function_fact_t *function = &pci->functions[i];
		if(!vtd_pci_function_is_requester_candidate(function)) continue;
		dmar_requester_proof_t proof;
		ret = dmar_resolve_requester(topology, pci, function, &proof);
		if(ret != 0) return ret;
		pci_function_identity_t function_identity =
			pci_function_identity_from_fact(function);
		if(proof.dmar_generation != topology->proof_generation
				|| !pci_function_identity_equal(
					&proof.function, &function_identity))
			return -ESTALE;
		size_t unit_index;
		for(unit_index = 0; unit_index < topology->drhd_count; unit_index++)
			if(topology->drhds[unit_index].register_base
					== proof.drhd_register_base
					&& topology->drhds[unit_index].segment
						== proof.function.location.segment)
				break;
		if(unit_index == topology->drhd_count) return -ENODEV;
		built.requesters[built.requester_count++] = (vtd_requester_plan_t) {
			.function = proof.function,
			.requester_id = proof.requester_id,
			.unit_index = unit_index,
			.explicit_scope = proof.explicit_scope,
		};
	}
	*plan = built;
	return 0;
}

int vtd_activation_plan_validate_pci(
		const vtd_activation_plan_t *plan,
		const pci_topology_snapshot_t *pci) {
	if(!plan || !pci || plan->topology_generation == 0
			|| plan->pci_generation == 0 || plan->unit_count == 0
			|| plan->unit_count > DMAR_MAX_DRHDS
			|| plan->requester_count > PCI_TOPOLOGY_MAX_FUNCTIONS)
		return -EINVAL;
	size_t expected_requester_count = 0;
	for(size_t i = 0; i < pci->count; i++)
		if(vtd_pci_function_is_requester_candidate(&pci->functions[i]))
			expected_requester_count++;
	if(plan->pci_generation != pci->generation
			|| plan->requester_count != expected_requester_count)
		return -ESTALE;
	int ret = pci_topology_validate(pci);
	if(ret != 0) return ret;
	for(size_t i = 0; i < plan->requester_count; i++) {
		const vtd_requester_plan_t *requester = &plan->requesters[i];
		if(requester->function.generation == 0
				|| requester->function.incarnation == 0
				|| requester->unit_index >= plan->unit_count)
			return -EINVAL;
		const pci_function_fact_t *function = NULL;
		ret = pci_topology_resolve_identity(
			pci, &requester->function, &function);
		uint16_t requester_id;
		if(ret != 0
				|| !vtd_pci_function_is_requester_candidate(function)
				|| !pci_requester_id_checked(requester->function.location.bus,
					requester->function.location.device,
					requester->function.location.function, &requester_id)
				|| requester_id != requester->requester_id)
			return -ESTALE;
		for(size_t j = 0; j < i; j++)
			if(pci_function_identity_equal(&requester->function,
					&plan->requesters[j].function))
				return -ESTALE;
	}
	return 0;
}

static bool vtd_storage_contains(const vtd_table_storage_t *storage,
	uintptr_t physical) {
	for(size_t i = 0; i < storage->unit_count; ++i)
		for(size_t j = 0; j < storage->allocated_page_count[i]; ++j)
			if(storage->physical[i][j] == physical) return true;
	return false;
}

void vtd_table_storage_release(const vtd_table_page_allocator_t *allocator,
		vtd_table_storage_t *storage) {
	if(!allocator || !allocator->free || !storage) return;
	for(size_t i = storage->unit_count; i > 0; --i) {
		size_t unit = i - 1;
		for(size_t j = storage->allocated_page_count[unit]; j > 0; --j) {
			size_t page = j - 1;
			allocator->free(allocator->private, storage->physical[unit][page],
				storage->virtual_address[unit][page]);
		}
	}
	memset(storage, 0, sizeof(*storage));
}

int vtd_table_storage_allocate(const vtd_activation_plan_t *plan,
		const vtd_table_page_allocator_t *allocator,
		vtd_table_storage_t *storage) {
	if(!plan || !allocator || !allocator->allocate || !allocator->free
			|| !storage || plan->unit_count == 0
			|| plan->unit_count > DMAR_MAX_DRHDS)
		return -EINVAL;
	memset(storage, 0, sizeof(*storage));
	storage->unit_count = plan->unit_count;
	for(size_t i = 0; i < plan->unit_count; ++i) {
		const vtd_unit_table_plan_t *table = &plan->tables[i];
		uint32_t count = (uint32_t)table->root_page_count
			+ table->context_page_count
			+ table->blocked_second_level_page_count;
		if(count == 0 || count > VTD_BLOCKED_TABLE_PAGES) {
			vtd_table_storage_release(allocator, storage);
			return -EINVAL;
		}
		storage->page_count[i] = (uint16_t)count;
		for(size_t j = 0; j < count; ++j) {
			uintptr_t physical;
			void *virtual_address;
			int ret = allocator->allocate(allocator->private,
				&physical, &virtual_address);
			if(ret != 0 || !virtual_address
					|| (physical & MEM_4KMASK)
					|| physical > UINT32_MAX) {
				vtd_table_storage_release(allocator, storage);
				return ret != 0 ? ret : -EINVAL;
			}
			if(vtd_storage_contains(storage, physical)) {
				allocator->free(allocator->private, physical, virtual_address);
				vtd_table_storage_release(allocator, storage);
				return -EEXIST;
			}
			storage->physical[i][j] = physical;
			storage->virtual_address[i][j] = virtual_address;
			storage->allocated_page_count[i]++;
			memset(virtual_address, 0, MEM_4K);
		}
	}
	return 0;
}

static int vtd_table_storage_validate(const vtd_activation_plan_t *plan,
		const vtd_table_storage_t *storage) {
	if(!plan || !storage || plan->unit_count == 0
			|| storage->unit_count != plan->unit_count)
		return -EINVAL;
	for(size_t i = 0; i < plan->unit_count; ++i) {
		const vtd_unit_table_plan_t *table = &plan->tables[i];
		if(table->root_page_count != 1
				|| table->context_page_count != VTD_CONTEXT_TABLE_COUNT
				|| table->blocked_second_level_page_count != 1
				|| !table->cover_all_requester_ids
				|| !table->require_dma32_table_pages
				|| storage->page_count[i] != VTD_BLOCKED_TABLE_PAGES
				|| storage->allocated_page_count[i] != VTD_BLOCKED_TABLE_PAGES)
			return -EINVAL;
		for(size_t j = 0; j < VTD_BLOCKED_TABLE_PAGES; ++j) {
			uintptr_t physical = storage->physical[i][j];
			if(!storage->virtual_address[i][j]
					|| (physical & MEM_4KMASK) || physical > UINT32_MAX)
				return -EINVAL;
			for(size_t previous_unit = 0; previous_unit <= i; ++previous_unit) {
				size_t limit = previous_unit == i ? j : VTD_BLOCKED_TABLE_PAGES;
				for(size_t previous_page = 0; previous_page < limit; ++previous_page)
					if(storage->physical[previous_unit][previous_page] == physical)
						return -EEXIST;
			}
		}
	}
	return 0;
}

int vtd_requester_audit_resolve(const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci,
		const pci_function_fact_t *target, vtd_requester_audit_t *audit) {
	if(!audit) return -EINVAL;
	dmar_requester_proof_t proof;
	int ret = dmar_resolve_requester(topology, pci, target, &proof);
	if(ret != 0) return ret;
	size_t unit_index;
	for(unit_index = 0; unit_index < topology->drhd_count; unit_index++) {
		if(topology->drhds[unit_index].register_base
				== proof.drhd_register_base
				&& topology->drhds[unit_index].segment
				== proof.function.location.segment)
			break;
	}
	if(unit_index == topology->drhd_count) return -ENODEV;
	*audit = (vtd_requester_audit_t) {
		.topology_generation = proof.dmar_generation,
		.function = proof.function,
		.requester_id = proof.requester_id,
		.unit_index = (uint8_t)unit_index,
		.explicit_scope = proof.explicit_scope,
		.direct_root_endpoint = proof.direct_root_endpoint,
	};
	return 0;
}

int vtd_requester_audit_resolve_with_rmrr(const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci,
		const pci_function_fact_t *target, vtd_requester_audit_t *audit) {
	if(!audit) return -EINVAL;
	dmar_requester_proof_t proof;
	int ret = dmar_resolve_boot_rmrr_requester(topology, pci, target, &proof);
	if(ret != 0) return ret;
	size_t unit_index;
	for(unit_index = 0; unit_index < topology->drhd_count; unit_index++) {
		if(topology->drhds[unit_index].register_base
				== proof.drhd_register_base
				&& topology->drhds[unit_index].segment
				== proof.function.location.segment)
			break;
	}
	if(unit_index == topology->drhd_count) return -ENODEV;
	uint64_t bases[DMAR_MAX_RMRRS];
	uint64_t limits[DMAR_MAX_RMRRS];
	size_t count = 0;
	ret = dmar_rmrr_ranges_for_requester(topology, pci, target, bases,
		limits, DMAR_MAX_RMRRS, &count);
	if(ret != 0) return ret;
	*audit = (vtd_requester_audit_t) {
		.topology_generation = proof.dmar_generation,
		.function = proof.function,
		.requester_id = proof.requester_id,
		.unit_index = (uint8_t)unit_index,
		.explicit_scope = proof.explicit_scope,
		.direct_root_endpoint = proof.direct_root_endpoint,
		.rmrr_count = (uint8_t)count,
	};
	for(size_t i = 0; i < count; i++) {
		audit->rmrrs[i].base = bases[i];
		audit->rmrrs[i].limit = limits[i];
	}
	return 0;
}

#ifndef ZERO_HOST_TEST
static irq_spinlock_t requester_audit_lock;
static pci_topology_snapshot_t requester_audit_snapshot;

static int vtd_requester_audit_common(uint16_t segment, uint8_t bus,
		uint8_t device, uint8_t function, bool allow_rmrr,
		vtd_requester_audit_t *audit) {
	if(!audit) return -EINVAL;
	const dmar_topology_t *topology = dmar_runtime_topology();
	if(!topology) return -ENODEV;

	pci_function_location_t location = {
		.segment = segment,
		.bus = bus,
		.device = device,
		.function = function,
	};

	/*
	 * 认领时 boot topology 可能只保留 MCFG 访问能力而非全量设备表；
	 * 第一次审计需要在锁内做一次有界 MCFG 枚举，再取得 target/bridge 事实。
	 */
	irq_flags_t irq_flags = irq_spinlock_acquire(&requester_audit_lock);
	pci_function_fact_t target;
	int ret = pci_function_current_fact(&location, &target);
	if(ret == -ENODEV) {
		int count = pci_enumerate_mcfg();
		if(count < 0) {
			irq_spinlock_release(&requester_audit_lock, irq_flags);
			return count;
		}
		ret = pci_function_current_fact(&location, &target);
	}
	if(ret == 0) {
		ret = pci_topology_snapshot_capture(&requester_audit_snapshot);
		if(ret == 0) {
			pci_function_identity_t identity =
				pci_function_identity_from_fact(&target);
			const pci_function_fact_t *resolved = NULL;
			if(pci_topology_resolve_identity(&requester_audit_snapshot,
					&identity, &resolved) != 0) {
				int count = pci_enumerate_mcfg();
				if(count < 0) ret = count;
				else ret = pci_topology_snapshot_capture(
					&requester_audit_snapshot);
			}
		}
	}
	if(ret == 0)
		ret = allow_rmrr
			? vtd_requester_audit_resolve_with_rmrr(topology,
				&requester_audit_snapshot, &target, audit)
			: vtd_requester_audit_resolve(topology,
				&requester_audit_snapshot, &target, audit);
	irq_spinlock_release(&requester_audit_lock, irq_flags);
	return ret;
}

int vtd_requester_audit(uint16_t segment, uint8_t bus, uint8_t device,
		uint8_t function, vtd_requester_audit_t *audit) {
	return vtd_requester_audit_common(segment, bus, device, function, false,
		audit);
}

int vtd_requester_audit_with_rmrr(uint16_t segment, uint8_t bus,
		uint8_t device, uint8_t function, vtd_requester_audit_t *audit) {
	return vtd_requester_audit_common(segment, bus, device, function, true,
		audit);
}
#endif

int vtd_table_image_build(const vtd_activation_plan_t *plan,
		vtd_table_storage_t *storage) {
	int ret = vtd_table_storage_validate(plan, storage);
	if(ret != 0) return ret;
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		for(size_t page = 0; page < VTD_BLOCKED_TABLE_PAGES; ++page)
			memset(storage->virtual_address[unit][page], 0, MEM_4K);
		uint64_t *root = storage->virtual_address[unit][0];
		uintptr_t blocked = storage->physical[unit][VTD_BLOCKED_TABLE_PAGES - 1];
		uint64_t context_high =
			((uint64_t)plan->tables[unit].blocked_domain_id
				<< VTD_CONTEXT_DOMAIN_SHIFT)
			| plan->units[unit].context_aw;
		for(size_t bus = 0; bus < VTD_CONTEXT_TABLE_COUNT; ++bus) {
			uintptr_t context_physical = storage->physical[unit][1 + bus];
			root[bus * 2] = context_physical | VTD_ROOT_PRESENT;
			uint64_t *context = storage->virtual_address[unit][1 + bus];
			for(size_t requester = 0; requester < 256; ++requester) {
				context[requester * 2] = blocked | VTD_CONTEXT_PRESENT;
				context[requester * 2 + 1] = context_high;
			}
		}
	}
	return 0;
}

int vtd_table_image_publish(const vtd_activation_plan_t *plan,
		const vtd_table_storage_t *storage,
		const vtd_table_publisher_t *publisher,
		vtd_table_publication_t *publication) {
	if(!publication) return -EINVAL;
	vtd_table_publication_t result = {0};
	int ret = vtd_table_storage_validate(plan, storage);
	if(ret != 0) return ret;
	result.unit_count = plan->unit_count;
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		if(plan->units[unit].table_writeback_required) {
			if(!publisher || !publisher->writeback) return -ENOTSUP;
			ret = publisher->writeback(publisher->private,
				storage->virtual_address[unit][VTD_BLOCKED_TABLE_PAGES - 1],
				MEM_4K);
			if(ret != 0) return ret;
			for(size_t bus = 0; bus < VTD_CONTEXT_TABLE_COUNT; ++bus) {
				ret = publisher->writeback(publisher->private,
					storage->virtual_address[unit][1 + bus], MEM_4K);
				if(ret != 0) return ret;
			}
			ret = publisher->writeback(publisher->private,
				storage->virtual_address[unit][0], MEM_4K);
			if(ret != 0) return ret;
		}
		result.unit_published[unit] = true;
	}
	ret = vtd_boot_rmrr_publish(publisher);
	if(ret != 0) return ret;
	*publication = result;
	return 0;
}

int vtd_activate_published_tables(const vtd_activation_plan_t *plan,
		const vtd_table_storage_t *storage,
		const vtd_table_publication_t *publication,
		const vtd_activation_backend_t *backend,
		vtd_activation_authority_t *authority,
		vtd_activation_receipt_t *receipt) {
	if(!publication || !backend || !backend->fault_ready
			|| !backend->install_root || !backend->flush_write_buffer
			|| !backend->invalidate_context
			|| !backend->invalidate_iotlb || !backend->requesters_ready
			|| !backend->enable_translation
			|| !backend->translation_enabled || !authority || !receipt)
		return -EINVAL;
	vtd_runtime_state_t state = vtd_activation_authority_state(authority);
	if(state == VTD_RUNTIME_PLAN_READY) {
		int begin_ret = vtd_activation_authority_begin(authority);
		if(begin_ret != 0) return begin_ret;
		state = VTD_RUNTIME_PREPARING;
	}
	if(state != VTD_RUNTIME_PREPARING
			&& state != VTD_RUNTIME_FAULT_COMMITTED)
		return -EBUSY;
	vtd_activation_receipt_t result;
	if(vtd_activation_authority_receipt_read(authority, &result) != 0)
		return -EAGAIN;
	result.topology_generation = plan ? plan->topology_generation : 0;
	result.unit_count = plan ? plan->unit_count : 0;
	int ret = vtd_table_storage_validate(plan, storage);
	if(ret != 0) {
		vtd_activation_fail(authority, &result, ret);
		*receipt = result;
		return ret;
	}
	if(publication->unit_count != plan->unit_count) {
		vtd_activation_fail(authority, &result, -EINVAL);
		*receipt = result;
		return -EINVAL;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit)
		if(!publication->unit_published[unit]) {
			vtd_activation_fail(authority, &result, -EINVAL);
			*receipt = result;
			return -EINVAL;
		}

	result.topology_generation = plan->topology_generation;
	result.unit_count = plan->unit_count;
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		if(!(result.fault_unmask_attempted_mask & bit)) {
			result.fault_unmask_attempted_mask |= bit;
			vtd_activation_state_publish(authority,
				VTD_RUNTIME_FAULT_COMMITTED, &result);
		}
		ret = backend->fault_ready(backend->private, unit);
		if(ret != 0) {
			vtd_activation_fail(authority, &result, ret);
			*receipt = result;
			return ret;
		}
		result.fault_ready_mask |= bit;
		vtd_activation_receipt_publish(authority, &result);
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		result.root_committed_mask |= bit;
		vtd_activation_state_publish(authority,
			VTD_RUNTIME_ROOT_COMMITTED, &result);
		diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_ROOT_COMMITTED, 0,
			VTD_DIAGNOSTIC_FLAGS, unit, result.root_committed_mask,
			storage->physical[unit][0], 0);
		ret = backend->install_root(backend->private, unit,
			storage->physical[unit][0]);
		if(ret != 0) {
			vtd_activation_fail(authority, &result, ret);
			*receipt = result;
			return ret;
		}
		result.root_installed_mask |= bit;
		vtd_activation_receipt_publish(authority, &result);
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		if(plan->units[unit].write_buffer_flush_required) {
			ret = backend->flush_write_buffer(backend->private, unit);
			if(ret != 0) {
				vtd_activation_fail(authority, &result, ret);
				*receipt = result;
				return ret;
			}
			result.write_buffer_flushed_mask |= UINT32_C(1) << unit;
			vtd_activation_receipt_publish(authority, &result);
		}
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		ret = backend->invalidate_context(backend->private, unit);
		if(ret != 0) {
			vtd_activation_fail(authority, &result, ret);
			*receipt = result;
			return ret;
		}
		result.context_invalidated_mask |= UINT32_C(1) << unit;
		vtd_activation_receipt_publish(authority, &result);
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		ret = backend->invalidate_iotlb(backend->private, unit);
		if(ret != 0) {
			vtd_activation_fail(authority, &result, ret);
			*receipt = result;
			return ret;
		}
		result.iotlb_invalidated_mask |= UINT32_C(1) << unit;
		vtd_activation_receipt_publish(authority, &result);
	}
	ret = backend->requesters_ready(backend->private);
	if(ret != 0) {
		vtd_activation_fail(authority, &result, ret);
		*receipt = result;
		return ret;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		result.translation_command_mask |= UINT32_C(1) << unit;
		vtd_activation_receipt_publish(authority, &result);
		diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_TRANSLATION_COMMAND, 0,
			VTD_DIAGNOSTIC_FLAGS, unit, result.translation_command_mask, 0, 0);
		ret = backend->enable_translation(backend->private, unit);
		if(ret != 0) {
			vtd_activation_fail(authority, &result, ret);
			*receipt = result;
			return ret;
		}
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		bool enabled = false;
		ret = backend->translation_enabled(backend->private, unit, &enabled);
		if(ret != 0 || !enabled) {
			int error = ret != 0 ? ret : -EIO;
			vtd_activation_fail(authority, &result, error);
			*receipt = result;
			return error;
		}
		result.translation_enabled_mask |= UINT32_C(1) << unit;
		vtd_activation_receipt_publish(authority, &result);
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		bool enabled = false;
		ret = backend->translation_enabled(backend->private, unit, &enabled);
		if(ret != 0 || !enabled) {
			int error = ret != 0 ? ret : -EIO;
			vtd_activation_fail(authority, &result, error);
			*receipt = result;
			return error;
		}
		result.final_translation_enabled_mask |= UINT32_C(1) << unit;
		vtd_activation_receipt_publish(authority, &result);
	}
	vtd_activation_state_publish(authority, VTD_RUNTIME_ACTIVE, &result);
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_ACTIVE, 0,
		VTD_DIAGNOSTIC_FLAGS, result.fault_ready_mask,
		result.root_installed_mask, result.translation_enabled_mask,
		result.final_translation_enabled_mask);
	*receipt = result;
	return 0;
}

void vtd_fault_log_init(vtd_fault_log_t *log) {
	if(log) memset(log, 0, sizeof(*log));
}

int vtd_fault_decode(uint64_t raw_low, uint64_t raw_high,
		vtd_fault_decoded_t *decoded) {
	if(!decoded || !(raw_high & VTD_LEGACY_FAULT_RECORD_VALID))
		return -EINVAL;
	*decoded = (vtd_fault_decoded_t) {
		.present = true,
		.is_write = (raw_high & BIT(62)) == 0,
		.pasid_valid = (raw_high & BIT(31)) != 0,
		.reason = (uint8_t)((raw_high >> 32) & 0xff),
		.requester_id = (uint16_t)(raw_high & 0xffff),
		.pasid = (uint16_t)((raw_high >> 40) & 0xffff),
		.fault_information = (uintptr_t)(raw_low & ~UINT64_C(0xfff)),
	};
	return 0;
}

int vtd_fault_log_append(vtd_fault_log_t *log,
		const vtd_activation_plan_t *plan, size_t unit, uint64_t timestamp_ns,
		uint32_t fault_status, uint64_t raw_low, uint64_t raw_high) {
	if(!log || !plan || plan->topology_generation == 0
			|| unit >= plan->unit_count || unit >= DMAR_MAX_DRHDS)
		return -EINVAL;
	if(log->overflowed) return -ENOSPC;
	if(log->count == VTD_FAULT_LOG_CAPACITY
			|| log->next_sequence == UINT64_MAX) {
		log->overflowed = true;
		return -ENOSPC;
	}
	const vtd_unit_profile_t *profile = &plan->units[unit];
	log->records[log->count++] = (vtd_fault_record_t) {
		.sequence = ++log->next_sequence,
		.epoch = log->current_epoch,
		.topology_generation = plan->topology_generation,
		.timestamp_ns = timestamp_ns,
		.register_base = profile->register_base,
		.raw_low = raw_low,
		.raw_high = raw_high,
		.segment = profile->segment,
		.unit = (uint8_t)unit,
		.fault_status = fault_status,
	};
	return 0;
}

const vtd_fault_record_t *vtd_fault_log_at(const vtd_fault_log_t *log,
		size_t index) {
	return log && index < log->count ? &log->records[index] : NULL;
}

int vtd_fault_drain_unit(vtd_fault_log_t *log,
		const vtd_activation_plan_t *plan, size_t unit, uint64_t timestamp_ns,
		const vtd_fault_drain_backend_t *backend,
		vtd_fault_drain_receipt_t *receipt) {
	if(!log || !plan || unit >= plan->unit_count || !backend
			|| !backend->read_status || !backend->read_record
			|| !backend->ack_record || !backend->clear_overflow
			|| !receipt)
		return -EINVAL;
	vtd_fault_drain_receipt_t result = {0};
	const size_t record_count = plan->units[unit].fault_record_count;
	if(record_count == 0 || record_count > VTD_FAULT_DRAIN_MAX_RECORDS) {
		result.fail_stop_required = true;
		*receipt = result;
		return -EINVAL;
	}
	for(size_t scan = 0; scan < VTD_FAULT_DRAIN_MAX_SCANS; ++scan) {
		uint32_t status = 0;
		int ret = backend->read_status(backend->private, unit, &status);
		if(ret != 0) {
			result.fail_stop_required = true;
			*receipt = result;
			return ret;
		}
		result.scans++;
		if(status & ~VTD_FAULT_STATUS_SUPPORTED_MASK) {
			result.fail_stop_required = true;
			*receipt = result;
			return -EIO;
		}
		size_t start = 0;
		if(status & VTD_FAULT_STATUS_PPF) {
			size_t index = (status & VTD_FAULT_STATUS_FRI_MASK)
				>> VTD_FAULT_STATUS_FRI_SHIFT;
			if(index >= record_count) {
				result.fail_stop_required = true;
				*receipt = result;
				return -EIO;
			}
			start = index;
		}
		bool saw_record = false;
		for(size_t i = 0; i < record_count; ++i) {
			size_t record = (start + i) % record_count;
			bool present = false;
			uint64_t raw_low = 0;
			uint64_t raw_high = 0;
			ret = backend->read_record(backend->private, unit, record,
				&present, &raw_low, &raw_high);
			if(ret != 0) {
				result.fail_stop_required = true;
				*receipt = result;
				return ret;
			}
			result.inspected++;
			if(!present) continue;
			saw_record = true;
			ret = vtd_fault_log_append(log, plan, unit, timestamp_ns,
				status, raw_low, raw_high);
			if(ret != 0) {
				result.fail_stop_required = true;
				*receipt = result;
				return ret;
			}
			result.persisted++;
			ret = backend->ack_record(backend->private, unit, record,
				raw_low, raw_high);
			if(ret != 0) {
				result.fail_stop_required = true;
				*receipt = result;
				return ret;
			}
			result.acknowledged++;
		}
		uint32_t after = 0;
		ret = backend->read_status(backend->private, unit, &after);
		if(ret != 0) {
			result.fail_stop_required = true;
			*receipt = result;
			return ret;
		}
		if(after & ~VTD_FAULT_STATUS_SUPPORTED_MASK) {
			result.fail_stop_required = true;
			*receipt = result;
			return -EIO;
		}
		if(after & VTD_FAULT_STATUS_PFO) {
			result.overflow_observed = true;
			result.fail_stop_required = true;
			if(log->hardware_overflow_count != UINT32_MAX)
				log->hardware_overflow_count++;
			log->last_overflow_fault_status = after;
			log->last_overflow_timestamp_ns = timestamp_ns;
			log->last_overflow_unit = (uint8_t)unit;
			ret = backend->clear_overflow(backend->private, unit);
			if(ret != 0) {
				*receipt = result;
				return ret;
			}
			ret = backend->read_status(backend->private, unit, &after);
			if(ret != 0 || (after & VTD_FAULT_STATUS_PFO)) {
				*receipt = result;
				return ret != 0 ? ret : -EIO;
			}
			*receipt = result;
			return -EIO;
		}
		if((after & VTD_FAULT_STATUS_PPF) || saw_record) continue;
		*receipt = result;
		return 0;
	}
	result.fail_stop_required = true;
	*receipt = result;
	return -EIO;
}

typedef struct vtd_legacy_fault_context {
	const vtd_activation_plan_t *plan;
	const vtd_register32_io_t *register32_io;
	const vtd_register_io_t *register_io;
} vtd_legacy_fault_context_t;

static int vtd_legacy_fault_read_status(void *private, size_t unit,
		uint32_t *status) {
	vtd_legacy_fault_context_t *context = private;
	return context->register32_io->read32(context->register32_io->private,
		unit, VTD_REG_FAULT_STATUS, status);
}

static int vtd_legacy_fault_clear_overflow(void *private, size_t unit) {
	vtd_legacy_fault_context_t *context = private;
	int ret = context->register32_io->write32(context->register32_io->private,
		unit, VTD_REG_FAULT_STATUS, VTD_FAULT_STATUS_PFO);
	if(ret != 0) return ret;
	uint32_t status;
	ret = context->register32_io->read32(context->register32_io->private,
		unit, VTD_REG_FAULT_STATUS, &status);
	return ret != 0 ? ret : (status & VTD_FAULT_STATUS_PFO) ? -EIO : 0;
}

static int vtd_legacy_fault_offset(const vtd_activation_plan_t *plan,
		size_t unit, size_t record, uint32_t *low, uint32_t *high) {
	if(!plan || !low || !high || unit >= plan->unit_count
			|| record >= plan->units[unit].fault_record_count)
		return -EINVAL;
	uint32_t base = plan->units[unit].fault_record_offset;
	if(record > (UINT32_MAX - base - 8U) / VTD_FAULT_RECORD_BYTES)
		return -EOVERFLOW;
	*low = base + (uint32_t)record * VTD_FAULT_RECORD_BYTES;
	*high = *low + 8U;
	if(*high > plan->units[unit].required_register_bytes - 8U)
		return -ERANGE;
	return 0;
}

static int vtd_legacy_fault_read(void *private, size_t unit, size_t record,
		bool *present, uint64_t *raw_low, uint64_t *raw_high) {
	vtd_legacy_fault_context_t *context = private;
	uint32_t low_offset;
	uint32_t high_offset;
	int ret = vtd_legacy_fault_offset(context->plan, unit, record,
		&low_offset, &high_offset);
	if(ret != 0) return ret;
	ret = context->register_io->read64(context->register_io->private,
		unit, high_offset, raw_high);
	if(ret != 0) return ret;
	*present = (*raw_high & VTD_LEGACY_FAULT_RECORD_VALID) != 0;
	if(!*present) {
		*raw_low = 0;
		return 0;
	}
	return context->register_io->read64(context->register_io->private,
		unit, low_offset, raw_low);
}

static int vtd_legacy_fault_ack(void *private, size_t unit, size_t record,
		uint64_t raw_low, uint64_t raw_high) {
	(void)raw_low;
	if(!(raw_high & VTD_LEGACY_FAULT_RECORD_VALID)) return -EINVAL;
	vtd_legacy_fault_context_t *context = private;
	uint32_t low_offset;
	uint32_t high_offset;
	int ret = vtd_legacy_fault_offset(context->plan, unit, record,
		&low_offset, &high_offset);
	if(ret != 0) return ret;
	return context->register_io->write64(context->register_io->private,
		unit, high_offset, VTD_LEGACY_FAULT_RECORD_VALID);
}

int vtd_fault_drain_legacy(vtd_fault_log_t *log,
		const vtd_activation_plan_t *plan, size_t unit, uint64_t timestamp_ns,
		const vtd_register32_io_t *register32_io,
		const vtd_register_io_t *register_io,
		vtd_fault_drain_receipt_t *receipt) {
	if(!register32_io || !register32_io->read32 || !register32_io->write32
			|| !register_io || !register_io->read64 || !register_io->write64)
		return -EINVAL;
	vtd_legacy_fault_context_t context = {
		.plan = plan,
		.register32_io = register32_io,
		.register_io = register_io,
	};
	vtd_fault_drain_backend_t backend = {
		.read_status = vtd_legacy_fault_read_status,
		.read_record = vtd_legacy_fault_read,
		.ack_record = vtd_legacy_fault_ack,
		.clear_overflow = vtd_legacy_fault_clear_overflow,
		.private = &context,
	};
	return vtd_fault_drain_unit(log, plan, unit, timestamp_ns,
		&backend, receipt);
}

static int vtd_fault_readiness_rollback(
		const vtd_fault_readiness_backend_t *backend,
		vtd_fault_readiness_receipt_t *result, int error) {
	for(size_t i = result->unit_count; i > 0; --i) {
		size_t unit = i - 1;
		uint32_t bit = UINT32_C(1) << unit;
		if(!(result->msi_program_attempted_mask & bit)) continue;
		if(backend->mask(backend->private, unit) == 0)
			result->msi_remasked_mask |= bit;
		else result->quarantine_required = true;
	}
	for(size_t i = result->unit_count; i > 0; --i) {
		size_t unit = i - 1;
		uint32_t bit = UINT32_C(1) << unit;
		if((result->msi_program_attempted_mask & bit)
				&& !(result->msi_remasked_mask & bit))
			continue;
		if(result->handler_registered_mask & bit) {
			int ret = backend->unregister_handler(backend->private, unit,
				result->vectors[unit]);
			if(ret != 0) {
				result->quarantine_required = true;
				continue;
			}
			result->handler_registered_mask &= ~bit;
		}
		if(result->vector_allocated_mask & bit) {
			int ret = ((result->msi_program_attempted_mask & bit)
					|| (result->vector_retired_mask & bit))
				? backend->retire_vector(backend->private, unit,
					result->vectors[unit])
				: backend->cancel_vector(backend->private, unit,
					result->vectors[unit]);
			if(ret != 0) result->quarantine_required = true;
			else {
				result->vector_allocated_mask &= ~bit;
				if(result->msi_program_attempted_mask & bit)
					result->vector_retired_mask |= bit;
			}
		}
	}
	return error;
}

static int vtd_fault_readiness_precommit_fail(
		const vtd_fault_readiness_backend_t *backend,
		vtd_activation_authority_t *authority,
		vtd_fault_readiness_receipt_t *result,
		vtd_fault_readiness_receipt_t *receipt, int error) {
	vtd_fault_readiness_rollback(backend, result, error);
	vtd_activation_receipt_t activation;
	if(vtd_activation_authority_receipt_read(authority, &activation) == 0) {
		if(result->quarantine_required)
			vtd_activation_claim_fatal(authority, &activation, error);
		else
			vtd_activation_fail(authority, &activation, error);
	}
	*receipt = *result;
	return error;
}

static void vtd_fault_readiness_remask_attempted(
		const vtd_activation_plan_t *plan,
		const vtd_fault_readiness_backend_t *backend,
		vtd_fault_readiness_receipt_t *result) {
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		if((result->unmask_attempted_mask & bit)
				&& backend->mask(backend->private, unit) == 0)
			result->remasked_mask |= bit;
	}
}

int vtd_fault_readiness_prepare(const vtd_activation_plan_t *plan,
		const vtd_fault_readiness_backend_t *backend,
		vtd_activation_authority_t *authority,
		vtd_fault_readiness_receipt_t *receipt) {
	if(!plan || plan->unit_count == 0 || plan->unit_count > DMAR_MAX_DRHDS
			|| !backend || !backend->mask || !backend->allocate_vector
			|| !backend->register_handler || !backend->program_msi
			|| !backend->initial_drain || !backend->unmask
			|| !backend->wait_quiet || !backend->post_drain
			|| !backend->unregister_handler || !backend->cancel_vector
			|| !backend->retire_vector || !authority || !receipt)
		return -EINVAL;
	if(vtd_activation_authority_state(authority) == VTD_RUNTIME_PLAN_READY) {
		int begin_ret = vtd_activation_authority_begin(authority);
		if(begin_ret != 0) return begin_ret;
	}
	if(vtd_activation_authority_state(authority) != VTD_RUNTIME_PREPARING)
		return -EBUSY;
	vtd_activation_receipt_t activation;
	if(vtd_activation_authority_receipt_read(authority, &activation) != 0)
		return -EAGAIN;
	vtd_fault_readiness_receipt_t result = {.unit_count = plan->unit_count};
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		int ret = backend->mask(backend->private, unit);
		if(ret != 0) return vtd_fault_readiness_precommit_fail(backend,
			authority, &result, receipt, ret);
		result.masked_mask |= bit;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		int ret = backend->allocate_vector(backend->private, unit,
			&result.vectors[unit]);
		if(ret != 0) return vtd_fault_readiness_precommit_fail(backend,
			authority, &result, receipt, ret);
		result.vector_allocated_mask |= bit;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		int ret = backend->register_handler(backend->private, unit,
			result.vectors[unit]);
		if(ret != 0) return vtd_fault_readiness_precommit_fail(backend,
			authority, &result, receipt, ret);
		result.handler_registered_mask |= bit;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		result.msi_program_attempted_mask |= bit;
		int ret = backend->program_msi(backend->private, unit,
			result.vectors[unit]);
		if(ret != 0) return vtd_fault_readiness_precommit_fail(backend,
			authority, &result, receipt, ret);
		result.msi_programmed_mask |= bit;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		int ret = backend->initial_drain(backend->private, unit);
		if(ret != 0) return vtd_fault_readiness_precommit_fail(backend,
			authority, &result, receipt, ret);
		result.initial_drain_mask |= bit;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		uint32_t bit = UINT32_C(1) << unit;
		result.unmask_attempted_mask |= bit;
		activation.fault_unmask_attempted_mask |= bit;
		vtd_activation_state_publish(authority,
			VTD_RUNTIME_FAULT_COMMITTED, &activation);
		int ret = backend->unmask(backend->private, unit);
		if(ret != 0) {
			result.quarantine_required = true;
			vtd_fault_readiness_remask_attempted(plan, backend, &result);
			vtd_activation_claim_fatal(authority, &activation, ret);
			*receipt = result;
			return ret;
		}
		result.unmasked_mask |= bit;
		if(backend->read_epoch) {
			uint64_t epoch = 0;
			int epoch_ret = backend->read_epoch(backend->private, unit,
				&epoch);
			if(epoch_ret != 0 || epoch == 0) {
				int error = epoch_ret != 0 ? epoch_ret : -EIO;
				result.quarantine_required = true;
				vtd_fault_readiness_remask_attempted(plan, backend,
					&result);
				vtd_activation_claim_fatal(authority, &activation,
					error);
				*receipt = result;
				return error;
			}
			result.fault_epoch[unit] = epoch;
			activation.fault_epoch[unit] = epoch;
		}
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		int ret = backend->wait_quiet(backend->private, unit,
			result.vectors[unit]);
		if(ret != 0) {
			result.quarantine_required = true;
			vtd_fault_readiness_remask_attempted(plan, backend, &result);
			vtd_activation_claim_fatal(authority, &activation, ret);
			*receipt = result;
			return ret;
		}
		result.quiet_mask |= UINT32_C(1) << unit;
	}
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		int ret = backend->post_drain(backend->private, unit);
		if(ret != 0) {
			result.quarantine_required = true;
			vtd_fault_readiness_remask_attempted(plan, backend, &result);
			vtd_activation_claim_fatal(authority, &activation, ret);
			*receipt = result;
			return ret;
		}
		uint32_t bit = UINT32_C(1) << unit;
		result.post_drain_mask |= bit;
		activation.fault_ready_mask |= bit;
		vtd_activation_receipt_publish(authority, &activation);
	}
	*receipt = result;
	return 0;
}

int vtd_fault_msi_build(uint32_t apic_id, uint8_t vector,
		vtd_fault_msi_t *msi) {
	if(!msi || apic_id > UINT8_MAX || vector < 0x20) return -EINVAL;
	*msi = (vtd_fault_msi_t) {
		.address = UINT32_C(0xfee00000) | (apic_id << 12),
		.upper_address = 0,
		.data = vector,
	};
	return 0;
}

int vtd_fault_event_reset_validate(const vtd_register32_io_t *register_io,
		size_t unit) {
	if(!register_io || !register_io->read32) return -EINVAL;
	uint32_t control;
	uint32_t upper;
	uint32_t address;
	uint32_t data;
	int ret = register_io->read32(register_io->private, unit,
		VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
	if(ret != 0) return ret;
	ret = register_io->read32(register_io->private, unit,
		VTD_FAULT_EVENT_UPPER_ADDRESS_OFFSET, &upper);
	if(ret != 0) return ret;
	ret = register_io->read32(register_io->private, unit,
		VTD_FAULT_EVENT_ADDRESS_OFFSET, &address);
	if(ret != 0) return ret;
	ret = register_io->read32(register_io->private, unit,
		VTD_FAULT_EVENT_DATA_OFFSET, &data);
	if(ret != 0) return ret;
	return control == VTD_FAULT_EVENT_MASKED
		&& upper == 0 && address == 0 && data == 0 ? 0 : -EIO;
}

int vtd_fault_event_program_masked(const vtd_register32_io_t *register_io,
		size_t unit, const vtd_fault_msi_t *msi) {
	if(!register_io || !register_io->read32 || !register_io->write32 || !msi)
		return -EINVAL;
	uint32_t control;
	int ret = register_io->read32(register_io->private, unit,
		VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
	if(ret != 0) return ret;
	ret = register_io->write32(register_io->private, unit,
		VTD_FAULT_EVENT_CONTROL_OFFSET, control | VTD_FAULT_EVENT_MASKED);
	if(ret != 0) return ret;
	ret = register_io->write32(register_io->private, unit,
		VTD_FAULT_EVENT_UPPER_ADDRESS_OFFSET, msi->upper_address);
	if(ret != 0) return ret;
	ret = register_io->write32(register_io->private, unit,
		VTD_FAULT_EVENT_ADDRESS_OFFSET, msi->address);
	if(ret != 0) return ret;
	return register_io->write32(register_io->private, unit,
		VTD_FAULT_EVENT_DATA_OFFSET, msi->data);
}

int vtd_fault_event_unmask(const vtd_register32_io_t *register_io,
		size_t unit) {
	if(!register_io || !register_io->read32 || !register_io->write32)
		return -EINVAL;
	uint32_t control;
	int ret = register_io->read32(register_io->private, unit,
		VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
	if(ret != 0) return ret;
	return register_io->write32(register_io->private, unit,
		VTD_FAULT_EVENT_CONTROL_OFFSET, control & ~VTD_FAULT_EVENT_MASKED);
}

int vtd_fault_event_wait_quiet(const vtd_register32_io_t *register_io,
		size_t unit, uint64_t timeout_ns) {
	if(!register_io || !register_io->read32 || timeout_ns == 0)
		return -EINVAL;
	uint64_t started = clocksource_ns();
	for(uint64_t iteration = 0; iteration < VTD_POLL_MAX_ITERATIONS;
			++iteration) {
		uint32_t control;
		int ret = register_io->read32(register_io->private, unit,
			VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
		if(ret != 0) return ret;
		if(!(control & (VTD_FAULT_EVENT_MASKED | VTD_FAULT_EVENT_PENDING)))
			return 0;
		if(clocksource_ns() - started >= timeout_ns) return -ETIMEDOUT;
		asm volatile("pause");
	}
	return -ETIMEDOUT;
}

int vtd_fault_runtime_init(vtd_fault_runtime_t *runtime,
		const vtd_activation_plan_t *plan,
		const vtd_register32_io_t *register32_io,
		const vtd_register_io_t *register_io, size_t unit) {
	if(!runtime || !plan || !register32_io || !register32_io->read32
			|| !register32_io->write32 || !register_io
			|| !register_io->read64 || !register_io->write64
			|| unit >= plan->unit_count)
		return -EINVAL;
	memset(runtime, 0, sizeof(*runtime));
	runtime->plan = plan;
	runtime->register32_io = register32_io;
	runtime->register_io = register_io;
	runtime->unit = (uint8_t)unit;
	vtd_fault_log_init(&runtime->log);
	return 0;
}

int vtd_fault_runtime_begin_epoch(vtd_fault_runtime_t *runtime,
		uint64_t *epoch) {
	if(!runtime || !runtime->plan || !runtime->register32_io
			|| !runtime->register_io)
		return -EINVAL;
	if(runtime->fail_stop) return -EPERM;
	if(runtime->log.current_epoch == UINT64_MAX) {
		runtime->fail_stop = true;
		return -EOVERFLOW;
	}
	runtime->log.current_epoch++;
	if(epoch) *epoch = runtime->log.current_epoch;
	return 0;
}

int vtd_fault_runtime_handle(vtd_fault_runtime_t *runtime,
		uint64_t timestamp_ns) {
	if(!runtime || !runtime->plan || !runtime->register32_io
			|| !runtime->register_io || runtime->fail_stop)
		return -EPERM;
	runtime->interrupt_count++;
	vtd_fault_drain_receipt_t receipt;
	int ret = vtd_fault_drain_legacy(&runtime->log, runtime->plan,
		runtime->unit, timestamp_ns, runtime->register32_io,
		runtime->register_io, &receipt);
	if(ret != 0 || receipt.fail_stop_required) runtime->fail_stop = true;
	return ret;
}

#ifndef ZERO_HOST_TEST
static struct intr_regs_frame *vtd_fault_handler(
		struct intr_regs_frame *frame, void *data) {
	vtd_fault_runtime_t *runtime = data;
	int ret = vtd_fault_runtime_handle(runtime, clocksource_ns());
	if(ret != 0 || runtime->fail_stop) {
		vtd_activation_receipt_t receipt;
		if(vtd_runtime_activation_receipt_read(&receipt) == 0)
			vtd_activation_claim_fatal(&runtime_authority, &receipt,
				ret != 0 ? ret : -EIO);
		panic("vtd: fault drain failed unit=%u error=%d",
			runtime->unit, ret);
	}
	return frame;
}

static int vtd_fault_mask(void *private, size_t unit) {
	vtd_fault_backend_context_t *context = private;
	uint32_t control;
	int ret = context->register32_io.read32(context->register32_io.private,
		unit, VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
	if(ret != 0) return ret;
	ret = context->register32_io.write32(context->register32_io.private,
		unit, VTD_FAULT_EVENT_CONTROL_OFFSET,
		control | VTD_FAULT_EVENT_MASKED);
	if(ret != 0) return ret;
	uint32_t readback;
	ret = context->register32_io.read32(context->register32_io.private,
		unit, VTD_FAULT_EVENT_CONTROL_OFFSET, &readback);
	return ret != 0 ? ret
		: (readback & VTD_FAULT_EVENT_MASKED) ? 0 : -EIO;
}

static int vtd_fault_allocate(void *private, size_t unit,
		uint8_t *vector) {
	(void)private;
	(void)unit;
	return external_vector_allocate(vector);
}

static int vtd_fault_register(void *private, size_t unit,
		uint8_t vector) {
	vtd_fault_backend_context_t *context = private;
	return intr_register_handler(vector, vtd_fault_handler,
		&context->runtimes[unit]);
}

static int vtd_fault_program(void *private, size_t unit,
		uint8_t vector) {
	vtd_fault_backend_context_t *context = private;
	vtd_fault_msi_t msi;
	int ret = vtd_fault_msi_build(context->destination_apic_id, vector, &msi);
	if(ret != 0) return ret;
	ret = vtd_fault_event_program_masked(&context->register32_io, unit, &msi);
	if(ret != 0) return ret;
	uint32_t control;
	uint32_t upper;
	uint32_t address;
	uint32_t data;
	ret = context->register32_io.read32(context->register32_io.private,
		unit, VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
	if(ret == 0) ret = context->register32_io.read32(
		context->register32_io.private, unit,
		VTD_FAULT_EVENT_UPPER_ADDRESS_OFFSET, &upper);
	if(ret == 0) ret = context->register32_io.read32(
		context->register32_io.private, unit,
		VTD_FAULT_EVENT_ADDRESS_OFFSET, &address);
	if(ret == 0) ret = context->register32_io.read32(
		context->register32_io.private, unit,
		VTD_FAULT_EVENT_DATA_OFFSET, &data);
	if(ret != 0) return ret;
	return (control & VTD_FAULT_EVENT_MASKED) && upper == msi.upper_address
		&& address == msi.address && data == msi.data ? 0 : -EIO;
}

static int vtd_fault_drain(void *private, size_t unit) {
	vtd_fault_backend_context_t *context = private;
	vtd_fault_drain_receipt_t receipt;
	int ret = vtd_fault_drain_legacy(&context->runtimes[unit].log,
		context->plan, unit, clocksource_ns(), &context->register32_io,
		&context->register64_io, &receipt);
	return ret != 0 ? ret : receipt.fail_stop_required ? -EIO : 0;
}

static int vtd_fault_unmask(void *private, size_t unit) {
	vtd_fault_backend_context_t *context = private;
	uint32_t control;
	int ret = context->register32_io.read32(context->register32_io.private,
		unit, VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
	if(ret != 0) return ret;
	/*
	 * epoch handoff 线性化点：只允许从已 mask、无 pending 的静默状态
	 * 开启新 epoch；旧 epoch 的 late record 仍归旧 epoch。
	 */
	if((control & VTD_FAULT_EVENT_MASKED) == 0
			|| (control & VTD_FAULT_EVENT_PENDING) != 0)
		return -EIO;
	uint64_t epoch = 0;
	ret = vtd_fault_runtime_begin_epoch(&context->runtimes[unit], &epoch);
	if(ret != 0) return ret;
	asm volatile("mfence" ::: "memory");
	ret = vtd_fault_event_unmask(&context->register32_io, unit);
	if(ret != 0) return ret;
	ret = context->register32_io.read32(context->register32_io.private,
		unit, VTD_FAULT_EVENT_CONTROL_OFFSET, &control);
	return ret != 0 ? ret
		: (control & VTD_FAULT_EVENT_MASKED) ? -EIO : 0;
}

static int vtd_fault_read_epoch(void *private, size_t unit,
		uint64_t *epoch) {
	vtd_fault_backend_context_t *context = private;
	if(!context || !context->plan || !epoch
			|| unit >= context->plan->unit_count)
		return -EINVAL;
	*epoch = context->runtimes[unit].log.current_epoch;
	return 0;
}

static int vtd_fault_wait_quiet(void *private, size_t unit,
		uint8_t vector) {
	vtd_fault_backend_context_t *context = private;
	int ret = vtd_fault_event_wait_quiet(&context->register32_io, unit,
		VTD_POLL_TIMEOUT_NS);
	if(ret != 0) return ret;
	uint64_t started = clocksource_ns();
	for(uint64_t iteration = 0; iteration < VTD_POLL_MAX_ITERATIONS;
			++iteration) {
		if(apic_vector_quiescent(vector)) return 0;
		if(clocksource_ns() - started >= VTD_POLL_TIMEOUT_NS)
			return -ETIMEDOUT;
		asm volatile("pause");
	}
	return -ETIMEDOUT;
}

static int vtd_fault_unregister(void *private, size_t unit,
		uint8_t vector) {
	vtd_fault_backend_context_t *context = private;
	return irq_unregister(vector, vtd_fault_handler,
		&context->runtimes[unit]);
}

static int vtd_fault_cancel(void *private, size_t unit,
		uint8_t vector) {
	(void)private;
	(void)unit;
	return external_vector_cancel(vector);
}

static int vtd_fault_retire(void *private, size_t unit,
		uint8_t vector) {
	(void)private;
	(void)unit;
	return external_vector_retire(vector);
}

int vtd_fault_backend_init(vtd_fault_backend_context_t *context,
		const vtd_activation_plan_t *plan,
		const dmar_register_windows_t *windows,
		vtd_fault_readiness_backend_t *backend) {
	if(!context || !plan || !windows || !backend || plan->unit_count == 0)
		return -EINVAL;
	int windows_ret = vtd_register_windows_validate(plan, windows);
	if(windows_ret != 0) return windows_ret;
	uint32_t apic_id = apic_get_self_id();
	if(apic_id > UINT8_MAX) return -ENOTSUP;
	memset(context, 0, sizeof(*context));
	context->plan = plan;
	context->destination_apic_id = apic_id;
	context->register_context = (vtd_register_window_io_t) {
		.plan = plan,
		.windows = windows,
	};
	context->register64_io = (vtd_register_io_t) {
		.read64 = vtd_register_read64,
		.write64 = vtd_register_write64,
		.private = &context->register_context,
	};
	context->register32_io = (vtd_register32_io_t) {
		.read32 = vtd_register_read32,
		.write32 = vtd_register_write32,
		.private = &context->register_context,
	};
	for(size_t unit = 0; unit < plan->unit_count; ++unit) {
		int ret = vtd_fault_event_reset_validate(
			&context->register32_io, unit);
		if(ret != 0) return ret;
		ret = vtd_fault_runtime_init(&context->runtimes[unit], plan,
			&context->register32_io, &context->register64_io, unit);
		if(ret != 0) return ret;
	}
	*backend = (vtd_fault_readiness_backend_t) {
		.mask = vtd_fault_mask,
		.allocate_vector = vtd_fault_allocate,
		.register_handler = vtd_fault_register,
		.program_msi = vtd_fault_program,
		.initial_drain = vtd_fault_drain,
		.unmask = vtd_fault_unmask,
		.wait_quiet = vtd_fault_wait_quiet,
		.read_epoch = vtd_fault_read_epoch,
		.post_drain = vtd_fault_drain,
		.unregister_handler = vtd_fault_unregister,
		.cancel_vector = vtd_fault_cancel,
		.retire_vector = vtd_fault_retire,
		.private = context,
	};
	return 0;
}

typedef struct vtd_activation_context {
	const vtd_activation_plan_t *plan;
	vtd_register_window_io_t register_context;
	vtd_register_io_t register64;
	vtd_register32_io_t register32;
	vtd_table_storage_t storage;
	vtd_table_publication_t publication;
	vtd_fault_readiness_backend_t fault_backend;
	vtd_fault_readiness_receipt_t fault_receipt;
	vtd_fault_backend_context_t fault;
} vtd_activation_context_t;

static vtd_activation_context_t activation_context;

static int vtd_pci_read_command(void *private, uint16_t segment, uint8_t bus,
		uint8_t device, uint8_t function, uint16_t *command) {
	(void)private;
	if(!command) return -EINVAL;
	uint32_t value = pci_read_config_segment(segment, bus, device, function,
		PCI_CONFIG_COMMAND, 2);
	if(value == UINT32_MAX) return -EIO;
	*command = (uint16_t)value;
	return 0;
}

static int vtd_poll32(const vtd_register32_io_t *io, size_t unit,
		uint32_t offset, uint32_t mask, uint32_t expected) {
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_BEGIN, 0,
		VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_32,
		unit, offset, mask, expected);
	uint64_t started = clocksource_ns();
	uint32_t value = 0;
	uint64_t iterations = 0;
	while(iterations < VTD_POLL_MAX_ITERATIONS
			&& clocksource_ns() - started < VTD_POLL_TIMEOUT_NS) {
		int ret = io->read32(io->private, unit, offset, &value);
		iterations++;
		if(ret != 0) {
			diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE,
				ret, VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_32,
				unit, offset, value, iterations);
			return ret;
		}
		if((value & mask) == expected) {
			diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE, 0,
				VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_32,
				unit, offset, value, iterations);
			return 0;
		}
		asm volatile("pause");
	}
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE, -ETIMEDOUT,
		VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_32,
		unit, offset, value, iterations);
	return -ETIMEDOUT;
}

static int vtd_poll64(const vtd_register_io_t *io, size_t unit,
		uint32_t offset, uint64_t mask, uint64_t expected) {
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_BEGIN, 0,
		VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_64,
		unit, offset, mask, expected);
	uint64_t started = clocksource_ns();
	uint64_t value = 0;
	uint64_t iterations = 0;
	while(iterations < VTD_POLL_MAX_ITERATIONS
			&& clocksource_ns() - started < VTD_POLL_TIMEOUT_NS) {
		int ret = io->read64(io->private, unit, offset, &value);
		iterations++;
		if(ret != 0) {
			diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE,
				ret, VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_64,
				unit, offset, value, iterations);
			return ret;
		}
		if((value & mask) == expected) {
			diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE, 0,
				VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_64,
				unit, offset, value, iterations);
			return 0;
		}
		asm volatile("pause");
	}
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE, -ETIMEDOUT,
		VTD_DIAGNOSTIC_FLAGS | DIAGNOSTIC_RECORD_FLAG_WIDTH_64,
		unit, offset, value, iterations);
	return -ETIMEDOUT;
}

static int vtd_activation_fault_ready(void *private, size_t unit) {
	vtd_activation_context_t *context = private;
	(void)unit;
	return context->fault_receipt.unmasked_mask
		== ((UINT32_C(1) << context->plan->unit_count) - 1U)
		? 0 : -EIO;
}

static int vtd_activation_install_root(void *private, size_t unit,
		uintptr_t root_physical) {
	vtd_activation_context_t *context = private;
	int ret = context->register64.write64(context->register64.private, unit,
		VTD_REG_ROOT_TABLE_ADDRESS, root_physical);
	if(ret != 0) return ret;
	uint64_t readback;
	ret = context->register64.read64(context->register64.private, unit,
		VTD_REG_ROOT_TABLE_ADDRESS, &readback);
	if(ret != 0 || readback != root_physical) return ret != 0 ? ret : -EIO;
	uint32_t command;
	ret = context->register32.read32(context->register32.private, unit,
		VTD_REG_GLOBAL_COMMAND, &command);
	if(ret != 0) return ret;
	ret = context->register32.write32(context->register32.private, unit,
		VTD_REG_GLOBAL_COMMAND, command | VTD_GLOBAL_COMMAND_SRTP);
	if(ret != 0) return ret;
	ret = vtd_poll32(&context->register32, unit, VTD_REG_GLOBAL_STATUS,
		VTD_GLOBAL_STATUS_RTPS, VTD_GLOBAL_STATUS_RTPS);
	if(ret != 0) return ret;
	ret = context->register64.read64(context->register64.private, unit,
		VTD_REG_ROOT_TABLE_ADDRESS, &readback);
	return ret != 0 ? ret : readback == root_physical ? 0 : -EIO;
}

static int vtd_activation_flush_write_buffer(void *private, size_t unit) {
	vtd_activation_context_t *context = private;
	if(!context->plan->units[unit].write_buffer_flush_required) return 0;
	uint32_t command;
	int ret = context->register32.read32(context->register32.private, unit,
		VTD_REG_GLOBAL_COMMAND, &command);
	if(ret != 0) return ret;
	ret = context->register32.write32(context->register32.private, unit,
		VTD_REG_GLOBAL_COMMAND, command | VTD_GLOBAL_COMMAND_WBF);
	if(ret != 0) return ret;
	return vtd_poll32(&context->register32, unit, VTD_REG_GLOBAL_STATUS,
		VTD_GLOBAL_STATUS_WBFS, 0);
}

static int vtd_activation_invalidate_context(void *private, size_t unit) {
	vtd_activation_context_t *context = private;
	int ret = context->register64.write64(context->register64.private, unit,
		VTD_REG_CONTEXT_COMMAND, VTD_CONTEXT_COMMAND_ICC
			| VTD_CONTEXT_COMMAND_GLOBAL);
	if(ret != 0) return ret;
	ret = vtd_poll64(&context->register64, unit,
		VTD_REG_CONTEXT_COMMAND, VTD_CONTEXT_COMMAND_ICC, 0);
	if(ret != 0) return ret;
	uint64_t command;
	ret = context->register64.read64(context->register64.private, unit,
		VTD_REG_CONTEXT_COMMAND, &command);
	return ret != 0 ? ret
		: (command & VTD_CONTEXT_ACTUAL_GRANULARITY_MASK)
			== VTD_CONTEXT_ACTUAL_GRANULARITY_GLOBAL ? 0 : -EIO;
}

static int vtd_activation_invalidate_iotlb(void *private, size_t unit) {
	vtd_activation_context_t *context = private;
	uint32_t offset = VTD_REGISTER_IOTLB_COMMAND_OFFSET(
		&context->plan->units[unit]);
	int ret = context->register64.write64(context->register64.private, unit,
		offset, VTD_IOTLB_IVT | VTD_IOTLB_GLOBAL);
	if(ret != 0) return ret;
	ret = vtd_poll64(&context->register64, unit, offset,
		VTD_IOTLB_IVT, 0);
	if(ret != 0) return ret;
	uint64_t command;
	ret = context->register64.read64(context->register64.private, unit,
		offset, &command);
	return ret != 0 ? ret
		: (command & VTD_IOTLB_ACTUAL_GRANULARITY_MASK)
			== VTD_IOTLB_ACTUAL_GRANULARITY_GLOBAL ? 0 : -EIO;
}

static int vtd_activation_enable_translation(void *private, size_t unit) {
	vtd_activation_context_t *context = private;
	uint32_t command;
	int ret = context->register32.read32(context->register32.private, unit,
		VTD_REG_GLOBAL_COMMAND, &command);
	if(ret != 0) return ret;
	return context->register32.write32(context->register32.private, unit,
		VTD_REG_GLOBAL_COMMAND, command | VTD_GLOBAL_COMMAND_TE);
}

static int vtd_activation_requesters_ready(void *private) {
	vtd_activation_context_t *context = private;
	if(context->plan->requester_audit_deferred) return 0;
	vtd_pci_command_reader_t reader = { .read = vtd_pci_read_command };
	vtd_preflight_receipt_t receipt;
	return vtd_preflight_requesters(context->plan, &reader, &receipt);
}

static int vtd_activation_translation_enabled(void *private, size_t unit,
		bool *enabled) {
	vtd_activation_context_t *context = private;
	if(!enabled) return -EINVAL;
	int ret = vtd_poll32(&context->register32, unit, VTD_REG_GLOBAL_STATUS,
		VTD_GLOBAL_STATUS_TE, VTD_GLOBAL_STATUS_TE);
	*enabled = ret == 0;
	return ret;
}

static int vtd_activation_writeback(void *private, const void *address,
		size_t size) {
	(void)private;
	return x86_cache_writeback_range(address, size);
}

#ifndef ZERO_HOST_TEST
static int vtd_allowing_prod_ready(void *private, size_t unit) {
	(void)private;
	if(!activation_context.plan
			|| unit >= activation_context.plan->unit_count)
		return -EINVAL;
	if(vtd_activation_authority_state(&runtime_authority)
			!= VTD_RUNTIME_ACTIVE)
		return -EPERM;
	vtd_activation_receipt_t receipt;
	if(vtd_activation_authority_receipt_read(&runtime_authority, &receipt)
			!= 0 || receipt.quarantine_required)
		return -EPERM;
	bool enabled = false;
	int ret = vtd_activation_translation_enabled(&activation_context,
		unit, &enabled);
	if(ret != 0) return ret;
	return enabled ? 0 : -EIO;
}

static int vtd_allowing_prod_context_entry(size_t unit,
		uint16_t requester_id, uint64_t **out_entry) {
	if(!activation_context.plan
			|| unit >= activation_context.plan->unit_count
			|| !out_entry)
		return -EINVAL;
	uint8_t bus = (uint8_t)(requester_id >> 8);
	uint8_t devfn = (uint8_t)requester_id;
	uint64_t *page = activation_context.storage.virtual_address[unit][1 + bus];
	if(!page) return -EINVAL;
	*out_entry = page + (size_t)devfn * 2U;
	return 0;
}

static int vtd_allowing_prod_read_context(void *private, size_t unit,
		uint16_t requester_id, uint64_t *low, uint64_t *high) {
	(void)private;
	if(!low || !high) return -EINVAL;
	uint64_t *entry;
	int ret = vtd_allowing_prod_context_entry(unit, requester_id, &entry);
	if(ret != 0) return ret;
	*low = entry[0];
	*high = entry[1];
	return 0;
}

static int vtd_allowing_prod_write_context(void *private, size_t unit,
		uint16_t requester_id, uint64_t low, uint64_t high) {
	(void)private;
	uint64_t *entry;
	int ret = vtd_allowing_prod_context_entry(unit, requester_id, &entry);
	if(ret != 0) return ret;
	entry[0] = low;
	entry[1] = high;
	if(activation_context.plan->units[unit].table_writeback_required) {
		ret = x86_cache_writeback_range(entry,
			sizeof(uint64_t) * 2U);
		if(ret != 0) return ret;
	}
	return 0;
}

static int vtd_allowing_prod_blocked_context(void *private, size_t unit,
		uint16_t requester_id, uint64_t *low, uint64_t *high) {
	(void)private;
	(void)requester_id;
	if(!activation_context.plan || !low || !high
			|| unit >= activation_context.plan->unit_count)
		return -EINVAL;
	uintptr_t blocked = activation_context.storage.physical[unit]
		[VTD_BLOCKED_TABLE_PAGES - 1];
	if(!blocked || (blocked & MEM_4KMASK)) return -EINVAL;
	*low = (uint64_t)blocked | VTD_CONTEXT_PRESENT;
	*high = ((uint64_t)activation_context.plan->tables[unit].blocked_domain_id
			<< VTD_CONTEXT_DOMAIN_SHIFT)
		| activation_context.plan->units[unit].context_aw;
	return 0;
}

static int vtd_allowing_prod_invalidate_context(void *private, size_t unit) {
	(void)private;
	return vtd_activation_invalidate_context(&activation_context, unit);
}

static int vtd_allowing_prod_invalidate_iotlb(void *private, size_t unit,
		uint16_t domain_id) {
	(void)private;
	(void)domain_id;
	return vtd_activation_invalidate_iotlb(&activation_context, unit);
}

int vtd_runtime_allowing_runtime_init(vtd_allowing_runtime_t *runtime,
		const vtd_activation_plan_t *plan, size_t unit,
		vtd_allowing_backend_t *backend) {
	if(!runtime || !backend || !plan) return -EINVAL;
	if(!activation_context.plan || activation_context.plan != plan)
		return -EPERM;
	vtd_allowing_context_ops_t ops = {
		.runtime_ready = vtd_allowing_prod_ready,
		.read_context = vtd_allowing_prod_read_context,
		.write_context = vtd_allowing_prod_write_context,
		.blocked_context = vtd_allowing_prod_blocked_context,
		.writeback = vtd_activation_writeback,
		.invalidate_context = vtd_allowing_prod_invalidate_context,
		.invalidate_iotlb = vtd_allowing_prod_invalidate_iotlb,
		.private = NULL,
	};
	return vtd_allowing_runtime_backend_init(runtime, plan, unit, &ops,
		backend);
}
#endif

static int vtd_activation_panic(int error,
		const vtd_activation_receipt_t *receipt) {
	panic("vtd: deny-all activation fatal error=%d fault=0x%x root_commit=0x%x root=0x%x",
		error, receipt->fault_ready_mask, receipt->root_committed_mask,
		receipt->root_installed_mask);
}

static int vtd_activation_precommit_fail(int error) {
	vtd_activation_receipt_t receipt;
	if(vtd_activation_authority_receipt_read(&runtime_authority, &receipt) == 0)
		vtd_activation_fail(&runtime_authority, &receipt, error);
	return error;
}

int vtd_runtime_activate_deny_all(const vtd_activation_plan_t *plan,
		const pci_topology_snapshot_t *pci,
		const dmar_register_windows_t *windows) {
	if(!plan || !windows)
		return -EINVAL;
	int ret = vtd_register_windows_validate(plan, windows);
	if(ret != 0) return ret;
	if(pci) {
		ret = vtd_activation_plan_validate_pci(plan, pci);
		if(ret != 0) return ret;
	}
	ret = vtd_activation_authority_begin(&runtime_authority);
	if(ret != 0) return ret;
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_ACTIVATION_BEGIN, 0,
		VTD_DIAGNOSTIC_FLAGS, plan->unit_count, plan->requester_count,
		plan->topology_generation, 0);
	memset(&activation_context, 0, sizeof(activation_context));
	activation_context.plan = plan;
	activation_context.register_context = (vtd_register_window_io_t) {
		.plan = plan, .windows = windows,
	};
	activation_context.register64 = (vtd_register_io_t) {
		.read64 = vtd_register_read64,
		.write64 = vtd_register_write64,
		.private = &activation_context.register_context,
	};
	activation_context.register32 = (vtd_register32_io_t) {
		.read32 = vtd_register_read32,
		.write32 = vtd_register_write32,
		.private = &activation_context.register_context,
	};
	vtd_pci_command_reader_t pci_reader = {
		.read = vtd_pci_read_command,
	};
	vtd_preflight_receipt_t requester_preflight = {0};
	if(!plan->requester_audit_deferred) {
		ret = vtd_preflight_requesters(plan, &pci_reader,
			&requester_preflight);
		if(ret != 0) return vtd_activation_precommit_fail(ret);
	}
	vtd_preflight_receipt_t preflight;
	ret = vtd_preflight_registers(plan, &activation_context.register32,
		&activation_context.register64, &preflight);
	if(ret != 0) {
		if(ret == -EBUSY) {
			for(size_t unit = 0; unit < plan->unit_count; ++unit) {
				uint32_t status;
				uint64_t context_command;
				uint64_t iotlb_command;
				if(activation_context.register32.read32(
						activation_context.register32.private, unit,
						VTD_REGISTER_GLOBAL_STATUS_OFFSET, &status) == 0
						&& activation_context.register64.read64(
						activation_context.register64.private, unit,
						VTD_REGISTER_CONTEXT_COMMAND_OFFSET, &context_command) == 0
						&& activation_context.register64.read64(
						activation_context.register64.private, unit,
						VTD_REGISTER_IOTLB_COMMAND_OFFSET(&plan->units[unit]),
						&iotlb_command) == 0)
					panic("vtd: register engine busy unit=%u status=0x%x ccmd=0x%llx iotlb=0x%llx",
						unit, status, (unsigned long long)context_command,
						iotlb_command);
			}
		}
		return vtd_activation_precommit_fail(ret);
	}
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_PREFLIGHT_COMPLETE, 0,
		VTD_DIAGNOSTIC_FLAGS, preflight.unit_checked_mask,
		requester_preflight.requester_checked_mask[0], plan->unit_count,
		plan->requester_count);
	vtd_table_page_allocator_t allocator = vtd_table_page_allocator();
	ret = vtd_table_storage_allocate(plan, &allocator,
		&activation_context.storage);
	if(ret != 0) return vtd_activation_precommit_fail(ret);
	ret = vtd_table_image_build(plan, &activation_context.storage);
	if(ret == 0)
		ret = vtd_boot_rmrr_install(plan, &activation_context.storage);
	if(ret == 0) {
		vtd_table_publisher_t publisher = {
			.writeback = vtd_activation_writeback,
		};
		ret = vtd_table_image_publish(plan, &activation_context.storage,
			&publisher, &activation_context.publication);
	}
	if(ret != 0) {
		vtd_table_storage_release(&allocator, &activation_context.storage);
		return vtd_activation_precommit_fail(ret);
	}
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_TABLES_PUBLISHED, 0,
		VTD_DIAGNOSTIC_FLAGS, activation_context.publication.unit_count,
		plan->unit_count, VTD_BLOCKED_TABLE_PAGES, 0);
	if(!plan->requester_audit_deferred) {
		ret = vtd_preflight_requesters(plan, &pci_reader, &preflight);
		if(ret != 0) {
			vtd_table_storage_release(&allocator,
				&activation_context.storage);
			return vtd_activation_precommit_fail(ret);
		}
	}
	ret = vtd_fault_backend_init(&activation_context.fault,
		plan, windows, &activation_context.fault_backend);
	if(ret != 0) {
		vtd_table_storage_release(&allocator, &activation_context.storage);
		return vtd_activation_precommit_fail(ret);
	}
	ret = vtd_fault_readiness_prepare(plan, &activation_context.fault_backend,
		&runtime_authority, &activation_context.fault_receipt);
	if(ret != 0) {
		if(vtd_runtime_state() == VTD_RUNTIME_FATAL_STOP) {
			vtd_activation_receipt_t fatal_receipt;
			if(vtd_runtime_activation_receipt_read(&fatal_receipt) != 0)
				fatal_receipt = (vtd_activation_receipt_t) {0};
			return vtd_activation_panic(ret, &fatal_receipt);
		}
		vtd_table_storage_release(&allocator, &activation_context.storage);
		return ret;
	}
	diagnostic_record_publish(DIAGNOSTIC_EVENT_VTD_FAULT_READY, 0,
		VTD_DIAGNOSTIC_FLAGS, activation_context.fault_receipt.unmasked_mask,
		activation_context.fault_receipt.post_drain_mask,
		activation_context.fault_receipt.msi_programmed_mask, 0);
	vtd_activation_backend_t activation_backend = {
		.fault_ready = vtd_activation_fault_ready,
		.install_root = vtd_activation_install_root,
		.flush_write_buffer = vtd_activation_flush_write_buffer,
		.invalidate_context = vtd_activation_invalidate_context,
		.invalidate_iotlb = vtd_activation_invalidate_iotlb,
		.requesters_ready = vtd_activation_requesters_ready,
		.enable_translation = vtd_activation_enable_translation,
		.translation_enabled = vtd_activation_translation_enabled,
		.private = &activation_context,
	};
	vtd_activation_receipt_t receipt;
	ret = vtd_activate_published_tables(plan, &activation_context.storage,
		&activation_context.publication, &activation_backend,
		&runtime_authority, &receipt);
	if(ret != 0 && vtd_runtime_state() == VTD_RUNTIME_FATAL_STOP)
		return vtd_activation_panic(ret, &receipt);
	return ret;
}
const vtd_fault_readiness_backend_t *vtd_runtime_fault_backend(void) {
	if(!activation_context.fault_backend.mask)
		return NULL;
	return &activation_context.fault_backend;
}

int vtd_runtime_fault_readiness_receipt_read(
		vtd_fault_readiness_receipt_t *receipt) {
	if(!receipt || !activation_context.fault_backend.mask)
		return -EINVAL;
	*receipt = activation_context.fault_receipt;
	return 0;
}

int vtd_runtime_fault_runtime_read(size_t unit,
		vtd_fault_runtime_t *runtime) {
	if(!runtime || !activation_context.plan
			|| unit >= activation_context.plan->unit_count
			|| !activation_context.fault_backend.mask)
		return -EINVAL;
	*runtime = activation_context.fault.runtimes[unit];
	return 0;
}
#endif

void vtd_runtime_plan(const dmar_topology_t *topology,
		const dmar_capability_snapshot_t *capabilities,
		const pci_topology_snapshot_t *pci) {
	int ret = vtd_build_activation_plan(topology, capabilities, pci,
		&runtime_plan);
	if(ret == 0) {
		runtime_plan_state = VTD_PLAN_READY;
		vtd_activation_authority_init(&runtime_authority, &runtime_plan);
		return;
	}
	memset(&runtime_plan, 0, sizeof(runtime_plan));
	vtd_activation_authority_init(&runtime_authority, NULL);
	runtime_plan_state = VTD_PLAN_REJECTED_UNSUPPORTED;
	if(topology && capabilities
			&& capabilities->topology_generation == topology->proof_generation
			&& !x86_cache_writeback_available())
		for(size_t i = 0; i < capabilities->drhd_count; i++)
			if((capabilities->drhds[i].extended_capability & VTD_ECAP_C) == 0) {
				runtime_plan_state = VTD_PLAN_REJECTED_CACHE_MAINTENANCE;
				break;
			}
}

void vtd_runtime_plan_invalidate(void) {
	memset(&runtime_plan, 0, sizeof(runtime_plan));
	vtd_activation_authority_init(&runtime_authority, NULL);
	runtime_plan_state = VTD_PLAN_UNAVAILABLE;
}

const vtd_activation_plan_t *vtd_runtime_activation_plan(void) {
	return runtime_plan_state == VTD_PLAN_READY ? &runtime_plan : NULL;
}

vtd_plan_state_t vtd_runtime_plan_state(void) {
	return runtime_plan_state;
}

vtd_runtime_state_t vtd_runtime_state(void) {
	return vtd_activation_authority_state(&runtime_authority);
}

int vtd_runtime_activation_receipt_read(vtd_activation_receipt_t *receipt) {
	return vtd_activation_authority_receipt_read(&runtime_authority, receipt);
}
