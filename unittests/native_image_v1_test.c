#include <string.h>

#include <service/native_image_v1.h>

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
	put_u32(image, NATIVE_IMAGE_V1_MAGIC);
	put_u16(image + 4, NATIVE_IMAGE_V1_VERSION);
	put_u64(image + 8, 512);
	put_u64(image + 16, 0x100010);
	put_u32(image + 24, 3);
	put_u32(image + 28, NATIVE_IMAGE_V1_HEADER_SIZE);
	uint8_t *record = image + NATIVE_IMAGE_V1_HEADER_SIZE;
	put_u64(record, 0x100000);
	put_u64(record + 8, 0x1000);
	put_u64(record + 16, 160);
	put_u64(record + 24, 64);
	put_u32(record + 32, NATIVE_IMAGE_V1_PROT_RX);
	record += NATIVE_IMAGE_V1_SEGMENT_RECORD_SIZE;
	put_u64(record, 0x200000);
	put_u64(record + 8, 0x1000);
	put_u64(record + 16, 224);
	put_u64(record + 24, 32);
	put_u32(record + 32, NATIVE_IMAGE_V1_PROT_R);
	record += NATIVE_IMAGE_V1_SEGMENT_RECORD_SIZE;
	put_u64(record, 0x300000);
	put_u64(record + 8, 0x2000);
	put_u64(record + 16, 256);
	put_u64(record + 24, 64);
	put_u32(record + 32, NATIVE_IMAGE_V1_PROT_RW);
}

bool native_image_v1_test(void) {
	uint8_t image[512];
	make_image(image);
	native_image_v1_policy_t policy = {
		.virtual_address_min = 0x10000,
		.virtual_address_max = 0x80000000,
		.page_size = 0x1000,
	};
	native_image_v1_t parsed;
	TEST_CHECK(native_image_v1_parse(image, sizeof(image), &policy, &parsed)
		== NATIVE_IMAGE_V1_OK);
	TEST_CHECK(parsed.segment_count == 3 && parsed.entry_point == 0x100010
		&& parsed.segments[0].protection == NATIVE_IMAGE_V1_PROT_RX
		&& parsed.segments[2].memory_size == 0x2000);

	uint8_t bad[512];
	memcpy(bad, image, sizeof(bad));
	put_u32(bad + 32, 1);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_NOT_SUPPORTED);
	memcpy(bad, image, sizeof(bad));
	put_u32(bad + 24, NATIVE_IMAGE_V1_MAX_SEGMENTS + 1);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_TOO_MANY_SEGMENTS);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 40 + 8, UINT64_MAX);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_BAD_FORMAT);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 40, UINT64_MAX - 0xfff);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_OVERFLOW);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 80, 0x100800);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_BAD_FORMAT);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 80, 0x100000);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_OVERLAP);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 16, 0x200010);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_BAD_ENTRY);
	memcpy(bad, image, sizeof(bad));
	put_u32(bad + 40 + 32, 7);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_BAD_FORMAT);
	memcpy(bad, image, sizeof(bad));
	put_u64(bad + 40 + 16, UINT64_MAX - 8);
	TEST_CHECK(native_image_v1_parse(bad, sizeof(bad), &policy, &parsed)
		== NATIVE_IMAGE_V1_OVERFLOW);
	return true;
}
