#include <kernel/acpi_snapshot.h>

#include <acpi/table.h>
#include <utils/memutils.h>

_Static_assert(sizeof(struct acpi_snapshot_record) == 24,
		"snapshot record layout changed");
_Static_assert(sizeof(struct acpi_snapshot_header) == 16
		+ ACPI_SNAPSHOT_MAX_TABLES * 24, "snapshot header layout changed");
_Static_assert(ACPI_SNAPSHOT_MAX_BYTES <= UINT32_MAX,
		"snapshot budget must fit total_bytes");

static bool align_up(size_t value, size_t *out) {
	if(value > SIZE_MAX - (ACPI_SNAPSHOT_ALIGNMENT - 1))
		return false;
	*out = (value + ACPI_SNAPSHOT_ALIGNMENT - 1)
		& ~(size_t)(ACPI_SNAPSHOT_ALIGNMENT - 1);
	return true;
}

static int source_validate(const struct acpi_snapshot_source *source) {
	if(!source || !source->bytes || source->length == 0
			|| source->orig_base == 0)
		return -EINVAL;
	if(source->orig_base > UINT64_MAX - source->length)
		return -EINVAL;

	if(source->rsdp) {
		const struct acpi_rsdp *rsdp = source->bytes;
		if(acpi_validate_rsdp(source->bytes, source->length) != 0)
			return -EINVAL;
		/* revision 0 没有 length 字段；只接受精确的 V1 长度。 */
		if(rsdp->revision == 0)
			return source->length == ACPI_RSDP_V1_SIZE ? 0 : -EINVAL;
		return rsdp->length == source->length ? 0 : -EINVAL;
	}

	if(source->length < ACPI_SDT_HEADER_SIZE)
		return -EINVAL;
	const uint8_t *signature = source->bytes;
	for(size_t i = 0; i < 4; i++)
		if(signature[i] < 0x20 || signature[i] > 0x7e)
			return -EINVAL;
	if(memcmp(signature, "RSDP", 4) == 0)
		return -EINVAL;
	const struct acpi_sdt_hdr *header = source->bytes;
	if(header->length != source->length)
		return -EINVAL;
	const uint8_t *bytes = source->bytes;
	uint8_t checksum = 0;
	for(size_t i = 0; i < source->length; i++) checksum += bytes[i];
	return checksum == 0 ? 0 : -EINVAL;
}

static void record_signature(const struct acpi_snapshot_source *source,
		uint8_t out[4]) {
	if(source->rsdp) {
		memcpy(out, "RSDP", 4);
		return;
	}
	memcpy(out, source->bytes, 4);
}

static int sources_validate(const struct acpi_snapshot_source *sources,
		size_t count) {
	size_t rsdp_count = 0;
	for(size_t i = 0; i < count; i++) {
		int ret = source_validate(&sources[i]);
		if(ret != 0) return ret;
		if(sources[i].rsdp) rsdp_count++;
		for(size_t j = 0; j < i; j++) {
			uint64_t left_end = sources[j].orig_base
				+ sources[j].length;
			uint64_t right_end = sources[i].orig_base
				+ sources[i].length;
			if(sources[j].orig_base == sources[i].orig_base
					|| (sources[j].orig_base < right_end
						&& sources[i].orig_base < left_end))
				return -EINVAL;
		}
	}
	return rsdp_count == 1 ? 0 : -EINVAL;
}

size_t acpi_snapshot_header_size(void) {
	return sizeof(struct acpi_snapshot_header);
}

int acpi_snapshot_measure(const struct acpi_snapshot_source *sources,
		size_t count, size_t *out_bytes) {
	if(!sources || count == 0 || !out_bytes)
		return -EINVAL;
	if(count > ACPI_SNAPSHOT_MAX_TABLES)
		return -ENOSPC;
	int ret = sources_validate(sources, count);
	if(ret != 0) return ret;

	size_t total = sizeof(struct acpi_snapshot_header);
	for(size_t i = 0; i < count; i++) {
		size_t aligned;
		if(!align_up(sources[i].length, &aligned))
			return -ENOSPC;
		if(aligned > ACPI_SNAPSHOT_MAX_BYTES - total)
			return -ENOSPC;
		total += aligned;
	}
	*out_bytes = total;
	return 0;
}

int acpi_snapshot_build(const struct acpi_snapshot_source *sources,
		size_t count, void *buffer, size_t capacity, size_t *out_bytes) {
	if(!buffer || !out_bytes)
		return -EINVAL;
	uintptr_t buffer_start = (uintptr_t)buffer;
	if(buffer_start & (ACPI_SNAPSHOT_ALIGNMENT - 1)
			|| capacity > SIZE_MAX - buffer_start)
		return -EINVAL;
	uintptr_t buffer_end = buffer_start + capacity;
	size_t needed;
	int ret = acpi_snapshot_measure(sources, count, &needed);
	if(ret != 0) return ret;
	if(capacity < needed)
		return -ENOSPC;

	/* 目标不能与任何源重叠；就地重建会先清掉源字节。 */
	for(size_t i = 0; i < count; i++) {
		uintptr_t source_start = (uintptr_t)sources[i].bytes;
		if(sources[i].length > SIZE_MAX - source_start)
			return -EINVAL;
		uintptr_t source_end = source_start + sources[i].length;
		if(source_start < buffer_end && buffer_start < source_end)
			return -EINVAL;
	}

	/*
	 * measure 已确认预算；这里再预计算对齐，保证写入阶段没有失败出口，
	 * 避免 header 已写而表内容未完成的部分快照。
	 */
	size_t aligned_lengths[ACPI_SNAPSHOT_MAX_TABLES];
	for(size_t i = 0; i < count; i++)
		if(!align_up(sources[i].length, &aligned_lengths[i]))
			return -ENOSPC;

	struct acpi_snapshot_header *header = buffer;
	memset(header, 0, sizeof(*header));
	header->magic = ACPI_SNAPSHOT_MAGIC;
	header->version = ACPI_SNAPSHOT_VERSION;
	header->table_count = (uint16_t)count;
	header->total_bytes = (uint32_t)needed;

	uint8_t *base = buffer;
	uint8_t *cursor = base + sizeof(*header);
	for(size_t i = 0; i < count; i++) {
		struct acpi_snapshot_record *record = &header->tables[i];
		size_t aligned = aligned_lengths[i];
		record->orig_base = sources[i].orig_base;
		record->offset = (uint32_t)(cursor - base);
		record->length = (uint32_t)sources[i].length;
		record_signature(&sources[i], record->signature);
		memcpy(cursor, sources[i].bytes, sources[i].length);
		memset(cursor + sources[i].length, 0, aligned - sources[i].length);
		cursor += aligned;
	}
	/*
	 * 页粒度映射会把 needed 之后的整页尾部暴露给 root；调用者可能把
	 * capacity 传成整页大小，因此这里把未使用的尾部清零。
	 */
	if(capacity > needed)
		memset(base + needed, 0, capacity - needed);
	*out_bytes = needed;
	return 0;
}
