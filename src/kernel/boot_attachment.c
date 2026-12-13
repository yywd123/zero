#include <kernel/boot_attachment.h>

#include <zero/errno.h>
#include <zero/experimental/construction.h>

#include <stdbool.h>
#include <utils/memutils.h>

static size_t align8(size_t value) {
	return (value + 7) & ~(size_t)7;
}

static bool base_valid(const boot_attachment_base_t *base) {
	if(!base || !base->process_self || !base->thread_self
			|| !base->root_quota_domain || !base->page_size
			|| (base->page_size & (base->page_size - 1))
			|| base->user_vaddr_min >= base->user_vaddr_max
			|| !base->audit_cookie)
		return false;
	if((base->bundle_address == 0) != (base->bundle_bytes == 0))
		return false;
	if(base->bundle_address
			&& ((base->bundle_address & (base->page_size - 1))
				|| base->bundle_address < base->user_vaddr_min
				|| base->bundle_address >= base->user_vaddr_max
				|| base->bundle_bytes
					> base->user_vaddr_max - base->bundle_address))
		return false;
	return true;
}

static bool fwmem_valid(const boot_attachment_fwmem_t *fwmem) {
	if(fwmem->flags & ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_FLAG_ABSENT)
		return fwmem->handle == 0 && fwmem->region_count == 0;
	return fwmem->handle && fwmem->region_count && fwmem->rsdp_physical;
}

size_t boot_attachment_size(bool with_fwmem, bool with_report) {
	size_t count = 1 + (with_fwmem ? 1 : 0) + (with_report ? 1 : 0);
	size_t header_end = sizeof(
		zero_experimental_construction_bootstrap_attachment_list_t)
		+ count * sizeof(
			zero_experimental_construction_bootstrap_attachment_t);
	size_t base_offset = align8(header_end);
	size_t base_length = sizeof(
		zero_experimental_construction_bootstrap_base_payload_t);
	size_t total = base_offset + base_length;
	if(with_fwmem) {
		size_t offset = align8(total);
		total = offset + sizeof(
			zero_experimental_construction_bootstrap_firmware_window_payload_t);
	}
	if(with_report) {
		size_t offset = align8(total);
		total = offset + sizeof(
			zero_experimental_construction_bootstrap_root_report_payload_t);
	}
	return total;
}

int boot_attachment_build(const boot_attachment_base_t *base,
		const boot_attachment_fwmem_t *fwmem,
		const boot_attachment_report_t *report,
		void *buffer, size_t capacity, size_t *out_size) {
	if(!buffer || !out_size || !base_valid(base))
		return -EINVAL;
	if(fwmem && !fwmem_valid(fwmem))
		return -EINVAL;
	if(report && (report->capacity < 9 || (report->address & 7)))
		return -EINVAL;
	size_t count = 1 + (fwmem ? 1 : 0) + (report ? 1 : 0);
	size_t header_end = sizeof(
		zero_experimental_construction_bootstrap_attachment_list_t)
		+ count * sizeof(
			zero_experimental_construction_bootstrap_attachment_t);
	size_t base_offset = align8(header_end);
	size_t base_length = sizeof(
		zero_experimental_construction_bootstrap_base_payload_t);
	size_t fwmem_offset = 0;
	size_t total = base_offset + base_length;
	if(fwmem) {
		fwmem_offset = align8(total);
		total = fwmem_offset + sizeof(
			zero_experimental_construction_bootstrap_firmware_window_payload_t);
	}
	size_t report_offset = 0;
	if(report) {
		report_offset = align8(total);
		total = report_offset + sizeof(
			zero_experimental_construction_bootstrap_root_report_payload_t);
	}
	if(total > ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAX_BYTES
			|| capacity < total)
		return -ENOSPC;

	memset(buffer, 0, total);
	uint8_t *bytes = buffer;
	zero_experimental_construction_bootstrap_attachment_list_t *list
		= (void *)bytes;
	list->magic = ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAGIC;
	list->version = ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_VERSION;
	list->size = (uint32_t)total;
	list->entry_count = (uint16_t)count;

	zero_experimental_construction_bootstrap_attachment_t *entries
		= (void *)(bytes + sizeof(*list));
	uint16_t entry = 0;
	entries[entry].key = ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_BASE;
	entries[entry].offset = (uint32_t)base_offset;
	entries[entry].length = (uint32_t)base_length;
	entry++;
	zero_experimental_construction_bootstrap_base_payload_t *base_payload
		= (void *)(bytes + base_offset);
	base_payload->header.version = 1;
	base_payload->header.size = (uint16_t)sizeof(*base_payload);
	base_payload->process_self = base->process_self;
	base_payload->thread_self = base->thread_self;
	base_payload->root_quota_domain = base->root_quota_domain;
	base_payload->boot_timestamp_ns = base->boot_timestamp_ns;
	base_payload->boot_generation = base->boot_generation;
	base_payload->page_size = base->page_size;
	base_payload->user_vaddr_min = base->user_vaddr_min;
	base_payload->user_vaddr_max = base->user_vaddr_max;
	base_payload->audit_cookie = base->audit_cookie;
	base_payload->bundle_address = base->bundle_address;
	base_payload->bundle_bytes = base->bundle_bytes;

	if(fwmem) {
		entries[entry].key
			= ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_FWMW;
		entries[entry].offset = (uint32_t)fwmem_offset;
		entries[entry].length = (uint32_t)sizeof(
			zero_experimental_construction_bootstrap_firmware_window_payload_t);
		zero_experimental_construction_bootstrap_firmware_window_payload_t *payload
			= (void *)(bytes + fwmem_offset);
		payload->header.version = 1;
		payload->header.size = (uint16_t)sizeof(*payload);
		payload->header.flags = fwmem->flags;
		payload->handle = fwmem->handle;
		payload->region_count = fwmem->region_count;
		payload->flags = fwmem->flags;
		payload->rsdp_physical = fwmem->rsdp_physical;
		entry++;
	}

	if(report) {
		entries[entry].key
			= ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_RPRT;
		entries[entry].offset = (uint32_t)report_offset;
		entries[entry].length = (uint32_t)sizeof(
			zero_experimental_construction_bootstrap_root_report_payload_t);
		zero_experimental_construction_bootstrap_root_report_payload_t *payload
			= (void *)(bytes + report_offset);
		payload->header.version = 1;
		payload->header.size = (uint16_t)sizeof(*payload);
		payload->address = report->address;
		payload->capacity = report->capacity;
	}

	list->crc32 = zero_experimental_construction_bootstrap_crc(buffer, total);
	*out_size = total;
	return 0;
}
