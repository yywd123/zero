#include <kernel/root_bundle_index.h>

static uint32_t read32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8
		| (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t read64(const uint8_t *p) {
	return (uint64_t)read32(p) | (uint64_t)read32(p + 4) << 32;
}

/* 先验证完整页的算术和窗口，后续相交检查只使用已验证的端点。 */
static bool page_range(uint64_t start, uint64_t bytes, uint64_t min,
		uint64_t max, uint64_t *rounded, uint64_t *end) {
	if(!bytes || (start & (ROOT_BUNDLE_PAGE_BYTES - 1))
			|| __builtin_add_overflow(bytes, ROOT_BUNDLE_PAGE_BYTES - 1, rounded))
		return false;
	*rounded &= ~(ROOT_BUNDLE_PAGE_BYTES - 1);
	return !__builtin_add_overflow(start, *rounded, end)
		&& start >= min && *end <= max;
}

root_bundle_index_status_t root_bundle_index_verify(const uint8_t *index,
		size_t index_readable_bytes, size_t actual_bytes,
		uint64_t user_min, uint64_t user_max, root_bundle_plan_t *out) {
	if(!index || !out || user_min >= user_max
			|| (user_min & (ROOT_BUNDLE_PAGE_BYTES - 1))
			|| (user_max & (ROOT_BUNDLE_PAGE_BYTES - 1)))
		return ROOT_BUNDLE_INDEX_INVALID_ARGUMENT;
	if(index_readable_bytes < ROOT_BUNDLE_INDEX_HEADER_BYTES
			|| actual_bytes < ROOT_BUNDLE_INDEX_HEADER_BYTES
			|| actual_bytes > ROOT_BUNDLE_MAX_BYTES)
		return ROOT_BUNDLE_INDEX_INPUT_INVALID;
	const uint8_t *bytes = index;
	static const uint8_t magic[16] = ROOT_BUNDLE_INDEX_MAGIC;
	for(unsigned i = 0; i < sizeof(magic); i++)
		if(bytes[i] != magic[i]) return ROOT_BUNDLE_INDEX_INPUT_INVALID;

	root_bundle_plan_t plan = {0};
	plan.index_bytes = read32(bytes + 16);
	plan.segment_count = read32(bytes + 20);
	if(!plan.segment_count || plan.segment_count > ROOT_BUNDLE_INDEX_MAX_SEGMENTS
			|| plan.index_bytes != ROOT_BUNDLE_INDEX_HEADER_BYTES
				+ ROOT_BUNDLE_INDEX_SEGMENT_BYTES * plan.segment_count
			|| plan.index_bytes > index_readable_bytes
			|| plan.index_bytes > actual_bytes
			|| read64(bytes + 24) != actual_bytes || read64(bytes + 72))
		return ROOT_BUNDLE_INDEX_INPUT_INVALID;
	plan.bundle_bytes = actual_bytes;
	plan.entry = read64(bytes + 32);
	plan.stack_base = read64(bytes + 40);
	plan.stack_bytes = read64(bytes + 48);
	plan.bootstrap_address = read64(bytes + 56);
	plan.bundle_address = read64(bytes + 64);
	if(!plan.stack_bytes || plan.stack_bytes > ROOT_BUNDLE_STACK_MAX_BYTES
			|| (plan.stack_bytes & (ROOT_BUNDLE_PAGE_BYTES - 1)))
		return ROOT_BUNDLE_INDEX_INPUT_INVALID;

	uint64_t starts[ROOT_BUNDLE_INDEX_MAX_SEGMENTS + 3];
	uint64_t ends[ROOT_BUNDLE_INDEX_MAX_SEGMENTS + 3];
	uint64_t rounded;
	starts[0] = plan.stack_base;
	starts[1] = plan.bootstrap_address;
	starts[2] = plan.bundle_address;
	if(!page_range(starts[0], plan.stack_bytes, user_min, user_max,
			&rounded, &ends[0])
			|| !page_range(starts[1], ROOT_BUNDLE_PAGE_BYTES, user_min, user_max,
				&rounded, &ends[1])
			|| !page_range(starts[2], actual_bytes, user_min, user_max,
				&plan.bundle_mapping_bytes, &ends[2]))
		return ROOT_BUNDLE_INDEX_INPUT_INVALID;
	plan.stack_pointer = ends[0] - 16;

	bool executable_entry = false;
	for(uint32_t i = 0; i < plan.segment_count; i++) {
		const uint8_t *record = bytes + ROOT_BUNDLE_INDEX_HEADER_BYTES
			+ i * ROOT_BUNDLE_INDEX_SEGMENT_BYTES;
		root_bundle_segment_t *segment = &plan.segments[i];
		segment->source_offset = read64(record);
		segment->file_bytes = read64(record + 8);
		segment->virtual_address = read64(record + 16);
		segment->memory_bytes = read64(record + 24);
		segment->protection = read32(record + 32);
		if(read32(record + 36)
				|| (segment->protection != ROOT_BUNDLE_PROTECTION_R
					&& segment->protection != ROOT_BUNDLE_PROTECTION_RW
					&& segment->protection != ROOT_BUNDLE_PROTECTION_RX)
				|| segment->file_bytes > segment->memory_bytes)
			return ROOT_BUNDLE_INDEX_INPUT_INVALID;
		/* 纯 BSS 不消费 source_offset。非空范围用减法拒绝 wraparound。 */
		if(segment->file_bytes && (segment->source_offset < plan.index_bytes
				|| segment->source_offset > actual_bytes
				|| segment->file_bytes > actual_bytes - segment->source_offset))
			return ROOT_BUNDLE_INDEX_INPUT_INVALID;
		starts[i + 3] = segment->virtual_address;
		if(!page_range(starts[i + 3], segment->memory_bytes, user_min, user_max,
				&segment->mapping_bytes, &ends[i + 3])
				|| segment->mapping_bytes > ROOT_BUNDLE_IMAGE_MAX_BYTES
					- plan.image_mapping_bytes)
			return ROOT_BUNDLE_INDEX_INPUT_INVALID;
		plan.image_mapping_bytes += segment->mapping_bytes;
		if(segment->protection == ROOT_BUNDLE_PROTECTION_RX
				&& plan.entry >= segment->virtual_address
				&& plan.entry - segment->virtual_address < segment->file_bytes)
			executable_entry = true;
	}
	if(!executable_entry) return ROOT_BUNDLE_INDEX_INPUT_INVALID;
	for(uint32_t i = 0; i < plan.segment_count + 3; i++)
		for(uint32_t j = 0; j < i; j++)
			if(starts[i] < ends[j] && starts[j] < ends[i])
				return ROOT_BUNDLE_INDEX_INPUT_INVALID;

	/* 唯一发布点；任何拒绝路径都没有写 out。 */
	*out = plan;
	return ROOT_BUNDLE_INDEX_OK;
}
