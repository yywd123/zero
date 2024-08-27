#include <utils/bitmap.h>

void bitmap_set(bitmap_t *bitmap, size_t index, size_t count, bool value) {
	if(index + count > bitmap->size || count == 0) {
		return;
	}

	uint8_t first = index & 7;
	uint8_t firstMask = 0xff << first;
	uint8_t *firstByte = &bitmap->data[index >> 3];

	if(first == 0) {
		goto skipfirst;
	}

	if(count <= 8ul - first) {
		uint8_t shift = 8ul - first - count;
		firstMask = ((firstMask << shift) & 0xff) >> shift;
		count = 0;
	} else {
		count -= 8ul - first;
		index += 8ul - first;
	}

	if(value) {
		*firstByte |= firstMask;
	} else {
		*firstByte &= ~firstMask;
	}

skipfirst:
	uint64_t middle = count >> 3;
	uint8_t middleMask = value ? 0xff : 0;

	for(register uint64_t i __asm__("rax") = 0; i < middle; ++i) {
		bitmap->data[index >> 3] = middleMask;
		index += 8;
	}

	count &= 7;

	uint8_t last = count;
	uint8_t lastMask = 0xff >> (8 - last);
	uint8_t *lastByte = &bitmap->data[index >> 3];

	if(value) {
		*lastByte |= lastMask;
	} else {
		*lastByte &= ~lastMask;
	}
}

bool bitmap_is_any_set_as(bitmap_t *bitmap, size_t index, size_t count, bool value) {
	if(index + count > bitmap->size || count == 0) {
		return false;
	}

	uint8_t first = index & 7;
	uint8_t firstMask = 0xff << first;
	uint8_t firstByte = bitmap->data[index >> 3];

	if(first == 0) {
		goto skipfirst;
	}

	if(count <= 8ul - first) {
		uint8_t shift = 8ul - first - count;
		firstMask = ((firstMask << shift) & 0xff) >> shift;
		count = 0;
	} else {
		count -= 8ul - first;
		index += 8ul - first;
	}

	if((firstByte & firstMask) != (value ? 0 : firstMask)) {
		return true;
	}

skipfirst:
	uint64_t middle = count >> 3;

	for(uint64_t i = 0; i < middle; ++i, index += 8) {
		if(bitmap->data[index >> 3] != (value ? 0 : 0xff)) {
			return true;
		}
	}

	count &= 7;

	uint8_t last = count;
	uint8_t lastMask = 0xff >> (8 - last);
	uint8_t lastByte = bitmap->data[index >> 3];

	return (lastByte & lastMask) != (value ? 0 : lastMask);
}

bool bitmap_is_all_set_as(bitmap_t *bitmap, size_t index, size_t count, bool value) {
	if(index + count > bitmap->size || count == 0) {
		return false;
	}

	uint8_t first = index & 7;
	uint8_t firstMask = 0xff << first;
	uint8_t firstByte = bitmap->data[index >> 3];

	if(first == 0) {
		goto skipfirst;
	}

	if(count <= 8ul - first) {
		uint8_t shift = 8ul - first - count;
		firstMask = ((firstMask << shift) & 0xff) >> shift;
		count = 0;
	} else {
		count -= 8ul - first;
		index += 8ul - first;
	}

	if((firstByte & firstMask) != (value ? firstMask : 0)) {
		return false;
	}

skipfirst:
	uint64_t middle = count >> 3;

	for(uint64_t i = 0; i < middle; ++i, index += 8) {
		if(bitmap->data[index >> 3] != (value ? 0xff : 0)) {
			return false;
		}
	}

	count &= 7;

	uint8_t last = count;
	uint8_t lastMask = 0xff >> (8 - last);
	uint8_t lastByte = bitmap->data[index >> 3];

	return (lastByte & lastMask) == (value ? lastMask : 0);
}
