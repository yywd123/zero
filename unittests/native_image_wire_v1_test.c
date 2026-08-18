#include <string.h>

#include <zero/experimental/native_image.h>

#include "test.h"

static void put_u16(uint8_t *bytes, uint16_t value) {
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
}

static void put_u32(uint8_t *bytes, uint32_t value) {
	for(unsigned i = 0; i < 4; i++) bytes[i] = (uint8_t)(value >> (i * 8));
}

static void put_u64(uint8_t *bytes, uint64_t value) {
	for(unsigned i = 0; i < 8; i++) bytes[i] = (uint8_t)(value >> (i * 8));
}

static void make_image(uint8_t image[512]) {
	memset(image, 0, 512);
	put_u32(image, ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC);
	put_u16(image + 4, ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION);
	put_u64(image + 8, 512);
	put_u64(image + 16, 0x100010);
	put_u32(image + 24, 3);
	put_u32(image + 28,
		ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE);
	uint8_t *record = image
		+ ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE;
	put_u64(record, 0x100000);
	put_u64(record + 8, 0x1000);
	put_u64(record + 16, 160);
	put_u64(record + 24, 64);
	put_u32(record + 32, ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RX);
	record += ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE;
	put_u64(record, 0x200000);
	put_u64(record + 8, 0x1000);
	put_u64(record + 16, 224);
	put_u64(record + 24, 32);
	put_u32(record + 32, ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_R);
	record += ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE;
	put_u64(record, 0x300000);
	put_u64(record + 8, 0x2000);
	put_u64(record + 16, 256);
	put_u64(record + 24, 64);
	put_u32(record + 32, ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RW);
}

bool native_image_wire_v1_test(void) {
	uint8_t image[512];
	make_image(image);
	zero_experimental_native_image_policy_t policy = {
		.virtual_address_min = 0x10000,
		.virtual_address_max = 0x80000000,
		.page_size = 0x1000,
	};
	zero_experimental_native_image_t parsed;
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(image,
		sizeof(image), &policy, &parsed) == ZERO_EXPERIMENTAL_NATIVE_IMAGE_OK);
	TEST_CHECK(parsed.segment_count == 3 && parsed.entry_point == 0x100010
		&& parsed.segments[0].protection
			== ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX
		&& parsed.segments[1].protection
			== ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_R
		&& parsed.segments[2].protection
			== ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RW
		&& parsed.segments[2].memory_size == 0x2000);

	uint8_t bad[512];
	memcpy(bad, image, sizeof(bad));
	put_u32(bad + 32, 1);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_NOT_SUPPORTED);
	memcpy(bad, image, sizeof(bad));
	put_u32(bad + 24, ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAX_SEGMENTS + 1);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_TOO_MANY_SEGMENTS);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 40 + 8, UINT64_MAX);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 40, UINT64_MAX - 0xfff);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERFLOW);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 80, 0x100800);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 80, 0x100000);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERLAP);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 16, 0x200010);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_ENTRY);
	memcpy(bad, image, sizeof(bad));
	put_u32(bad + 40 + 32, 7);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 40 + 16, UINT64_MAX - 8);
	TEST_CHECK(zero_experimental_native_image_parse_wire_v1(bad,
		sizeof(bad), &policy, &parsed)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERFLOW);
	return true;
}
