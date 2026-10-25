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
			|| !base->root_resource_domain || !base->page_size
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

static bool fwtb_valid(const boot_attachment_fwtb_t *fwtb,
		uint64_t page_size) {
	if(fwtb->flags & ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_FLAG_ABSENT)
		return fwtb->address == 0 && fwtb->bytes == 0;
	return fwtb->address && fwtb->bytes
		&& !(fwtb->address & (page_size - 1))
		&& fwtb->bytes
			<= ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAX_FIRMWARE_TABLE_BYTES;
}

size_t boot_attachment_size(bool with_fwtb) {
	size_t count = with_fwtb ? 2 : 1;
	size_t header_end = sizeof(
		zero_experimental_construction_bootstrap_attachment_list_t)
		+ count * sizeof(
			zero_experimental_construction_bootstrap_attachment_t);
	size_t base_offset = align8(header_end);
	size_t base_length = sizeof(
		zero_experimental_construction_bootstrap_base_payload_t);
	if(!with_fwtb)
		return base_offset + base_length;
	size_t fwtb_offset = align8(base_offset + base_length);
	return fwtb_offset + sizeof(
		zero_experimental_construction_bootstrap_firmware_tables_payload_t);
}

int boot_attachment_build(const boot_attachment_base_t *base,
		const boot_attachment_fwtb_t *fwtb, void *buffer, size_t capacity,
		size_t *out_size) {
	if(!buffer || !out_size || !base_valid(base))
		return -EINVAL;
	if(fwtb && !fwtb_valid(fwtb, base->page_size))
		return -EINVAL;
	size_t count = fwtb ? 2 : 1;
	size_t header_end = sizeof(
		zero_experimental_construction_bootstrap_attachment_list_t)
		+ count * sizeof(
			zero_experimental_construction_bootstrap_attachment_t);
	size_t base_offset = align8(header_end);
	size_t base_length = sizeof(
		zero_experimental_construction_bootstrap_base_payload_t);
	size_t fwtb_offset = fwtb ? align8(base_offset + base_length) : 0;
	size_t fwtb_length = fwtb ? sizeof(
		zero_experimental_construction_bootstrap_firmware_tables_payload_t)
		: 0;
	size_t total = boot_attachment_size(fwtb != NULL);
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
	entries[0].key = ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_BASE;
	entries[0].offset = (uint32_t)base_offset;
	entries[0].length = (uint32_t)base_length;
	zero_experimental_construction_bootstrap_base_payload_t *base_payload
		= (void *)(bytes + base_offset);
	base_payload->header.version = 1;
	base_payload->header.size = (uint16_t)sizeof(*base_payload);
	base_payload->process_self = base->process_self;
	base_payload->thread_self = base->thread_self;
	base_payload->root_resource_domain = base->root_resource_domain;
	base_payload->boot_timestamp_ns = base->boot_timestamp_ns;
	base_payload->boot_generation = base->boot_generation;
	base_payload->page_size = base->page_size;
	base_payload->user_vaddr_min = base->user_vaddr_min;
	base_payload->user_vaddr_max = base->user_vaddr_max;
	base_payload->audit_cookie = base->audit_cookie;
	base_payload->bundle_address = base->bundle_address;
	base_payload->bundle_bytes = base->bundle_bytes;

	if(fwtb) {
		entries[1].key
			= ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_FWTB;
		entries[1].offset = (uint32_t)fwtb_offset;
		entries[1].length = (uint32_t)fwtb_length;
		zero_experimental_construction_bootstrap_firmware_tables_payload_t *payload
			= (void *)(bytes + fwtb_offset);
		payload->header.version = 1;
		payload->header.size = (uint16_t)sizeof(*payload);
		payload->header.flags = fwtb->flags;
		payload->address = fwtb->address;
		payload->bytes = fwtb->bytes;
		payload->generation = fwtb->generation;
		payload->table_count = fwtb->table_count;
		payload->flags = fwtb->flags;
	}

	list->crc32 = zero_experimental_construction_bootstrap_crc(buffer, total);
	*out_size = total;
	return 0;
}
