#include <zero/experimental/native_image.h>

static uint16_t read_u16(const uint8_t *bytes) {
	return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

static uint32_t read_u32(const uint8_t *bytes) {
	return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8
		| (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static uint64_t read_u64(const uint8_t *bytes) {
	return (uint64_t)read_u32(bytes) | (uint64_t)read_u32(bytes + 4) << 32;
}

static bool add_overflows(uint64_t left, uint64_t right, uint64_t *out) {
	return __builtin_add_overflow(left, right, out);
}

static bool ranges_overlap(uint64_t left_start, uint64_t left_size,
		uint64_t right_start, uint64_t right_size) {
	return left_start < right_start + right_size
		&& right_start < left_start + left_size;
}

zero_experimental_native_image_status_t
zero_experimental_native_image_parse_wire_v1(const void *image,
		size_t image_size,
		const zero_experimental_native_image_policy_t *policy,
		zero_experimental_native_image_t *out_image) {
	if(!image || !policy || !out_image
			|| image_size < ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE
			|| policy->virtual_address_min >= policy->virtual_address_max
			|| policy->page_size == 0
			|| (policy->page_size & (policy->page_size - 1)) != 0)
		return ZERO_EXPERIMENTAL_NATIVE_IMAGE_INVALID_ARGUMENT;

	const uint8_t *bytes = image;
	if(read_u32(bytes) != ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC
			|| read_u16(bytes + 4)
				!= ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION
			|| read_u16(bytes + 6) != 0 || read_u64(bytes + 8) != image_size)
		return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT;
	uint64_t entry = read_u64(bytes + 16);
	uint32_t count = read_u32(bytes + 24);
	uint32_t table_offset = read_u32(bytes + 28);
	if(read_u32(bytes + 32) != 0)
		return ZERO_EXPERIMENTAL_NATIVE_IMAGE_NOT_SUPPORTED;
	if(read_u32(bytes + 36) != 0 || count == 0
			|| table_offset
				< ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE
			|| (table_offset & 7U) != 0)
		return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT;
	if(count > ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAX_SEGMENTS
			|| count > ZERO_EXPERIMENTAL_NATIVE_IMAGE_MAX_SEGMENTS)
		return ZERO_EXPERIMENTAL_NATIVE_IMAGE_TOO_MANY_SEGMENTS;
	uint64_t table_size = (uint64_t)count
		* ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE;
	uint64_t table_end;
	if(add_overflows(table_offset, table_size, &table_end)
			|| table_end > image_size)
		return ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERFLOW;

	zero_experimental_native_image_t parsed = {
		.entry_point = entry,
		.segment_count = count,
	};
	bool entry_is_executable = false;
	for(uint32_t i = 0; i < count; i++) {
		const uint8_t *record = bytes + table_offset + i
			* ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE;
		zero_experimental_native_image_segment_t *segment =
			&parsed.segments[i];
		segment->virtual_address = read_u64(record);
		segment->memory_size = read_u64(record + 8);
		segment->data_offset = read_u64(record + 16);
		segment->data_size = read_u64(record + 24);
		uint32_t wire_protection = read_u32(record + 32);
		if(read_u32(record + 36) != 0)
			return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT;
		switch(wire_protection) {
		case ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_R:
			segment->protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_R;
			break;
		case ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RW:
			segment->protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RW;
			break;
		case ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RX:
			segment->protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX;
			break;
		default: return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT;
		}
		if(segment->memory_size == 0
				|| (segment->virtual_address & (policy->page_size - 1)) != 0
				|| (segment->memory_size & (policy->page_size - 1)) != 0
				|| segment->data_size > segment->memory_size)
			return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT;
		uint64_t virtual_end;
		if(add_overflows(segment->virtual_address, segment->memory_size,
				&virtual_end))
			return ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERFLOW;
		if(segment->virtual_address < policy->virtual_address_min
				|| virtual_end > policy->virtual_address_max)
			return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT;
		if(segment->data_size == 0) {
			if(segment->data_offset != 0)
				return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT;
		} else {
			uint64_t data_end;
			if(segment->data_offset < table_end
					|| add_overflows(segment->data_offset, segment->data_size,
						&data_end) || data_end > image_size)
				return ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERFLOW;
		}
		for(uint32_t previous = 0; previous < i; previous++) {
			const zero_experimental_native_image_segment_t *other =
				&parsed.segments[previous];
			if(ranges_overlap(segment->virtual_address, segment->memory_size,
					other->virtual_address, other->memory_size))
				return ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERLAP;
			if(segment->data_size != 0 && other->data_size != 0
					&& ranges_overlap(segment->data_offset, segment->data_size,
						other->data_offset, other->data_size))
				return ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERLAP;
		}
		if(segment->protection == ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX
				&& entry >= segment->virtual_address && entry < virtual_end)
			entry_is_executable = true;
	}
	if(!entry_is_executable) return ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_ENTRY;
	*out_image = parsed;
	return ZERO_EXPERIMENTAL_NATIVE_IMAGE_OK;
}
