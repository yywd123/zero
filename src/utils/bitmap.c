#include <utils/bitmap.h>

#include <utils/memutils.h>

int bitmap_set(bitmap_t *bitmap, size_t index, size_t count, bool value) {
	if (!count) return 0;

	if(index + count > bitmap->size) {
		return -1;
	}

	uint8_t first = index & 7;
	uint8_t first_mask = 0xff << first;
	uint8_t *first_byte = &bitmap->data[index >> 3];

	if(first) {
		uint8_t first_remains = 8 - first;
		if(count <= first_remains) {
			uint8_t shift = first_remains - count;
			first_mask &= (0xff >> shift);
			count = 0;
		} else {
			count -= first_remains;
			index += first_remains;
		}

		if(value) {
			*first_byte |= first_mask;
		} else {
			*first_byte &= ~first_mask;
		}

		if (!count) {
			return 1;
		}
	}

	uint64_t middle = count >> 3;
	memset(&bitmap->data[index >> 3], value ? 0xff : 0, middle);
	index += middle << 3;

	count &= 7;

	uint8_t last_remains = 8 - count;
	uint8_t last_mask = 0xff >> last_remains;
	uint8_t *last_byte = &bitmap->data[index >> 3];

	if(value) {
		*last_byte |= last_mask;
	} else {
		*last_byte &= ~last_mask;
	}

	return 1;
}

int bitmap_is_any_set_as(bitmap_t *bitmap, size_t index, size_t count, bool value) {
	if (count == 0) return 0;

	if(index + count > bitmap->size) {
		return -1;
	}

	uint8_t first = index & 7;
	uint8_t first_mask = 0xff << first;
	uint8_t first_byte = bitmap->data[index >> 3];

	if(first) {
		uint8_t first_remains = 8 - first;
		if(count <= first_remains) {
			uint8_t shift = first_remains - count;
			first_mask = first_mask & (0xff >> shift);
			count = 0;
		} else {
			count -= first_remains;
			index += first_remains;
		}

		if((first_byte & first_mask) != (value ? 0 : first_mask)) {
			return 1;
		}

		if (count <= 0) {
			return 0;
		}
	}

	uint64_t middle = count >> 3;
	uint8_t middle_mask = value ? 0 : 0xff;
	size_t byte_index = index >> 3;

	// for(uint64_t i = 0; i < middle; ++i, ++byte_index) {
	// 	if(bitmap->data[byte_index] != middle_mask) {
	// 		return 1;
	// 	}
	// }

	if (memuniq(&bitmap->data[byte_index], middle, middle_mask) != middle) {
		return 1;
	}

	index += middle << 3;
	count &= 7;

	uint8_t last_remains = 8 - count;
	uint8_t last_mask = 0xff >> last_remains;
	uint8_t last_byte = bitmap->data[index >> 3];

	return (last_byte & last_mask) != (value ? 0 : last_mask);
}

int bitmap_is_all_set_as(bitmap_t *bitmap, size_t index, size_t count, bool value) {
	if (count == 0) return 0;

	if(index + count > bitmap->size) {
		return -1;
	}

	uint8_t first = index & 7;
	uint8_t first_mask = 0xff << first;
	uint8_t first_byte = bitmap->data[index >> 3];

	if(first != 0) {
		uint8_t first_remains = 8 - first;
		if(count <= first_remains) {
			uint8_t shift = first_remains - count;
			first_mask = first_mask & (0xff >> shift);
			count = 0;
		} else {
			count -= first_remains;
			index += first_remains;
		}

		if((first_byte & first_mask) != (value ? first_mask : 0)) {
			return 0;
		}

		if (count <= 0) {
			return 1;
		}
	}

	uint64_t middle = count >> 3;
	uint8_t middle_mask = value ? 0xff : 0;
	size_t byte_index = index >> 3;

	// for(uint64_t i = 0; i < middle; ++i, ++byte_index) {
	// 	if(bitmap->data[byte_index] != middle_mask) {
	// 		return 0;
	// 	}
	// }

	if (memuniq(&bitmap->data[byte_index], middle, middle_mask) != middle) {
		return 0;
	}

	index += middle << 3;
	count &= 7;

	uint8_t last_remains = 8 - count;
	uint8_t last_mask = 0xff >> last_remains;
	uint8_t last_byte = bitmap->data[index >> 3];

	return (last_byte & last_mask) == (value ? last_mask : 0);
}
