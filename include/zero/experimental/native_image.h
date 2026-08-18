#pragma once

#include <stddef.h>
#include <stdint.h>

#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC 0x56494e5aU
#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION 1U
#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE 40U
#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE 40U
#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAX_SEGMENTS 8U
#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_R 1U
#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RW 3U
#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RX 5U

#define ZERO_EXPERIMENTAL_NATIVE_IMAGE_MAX_SEGMENTS 8U

typedef enum zero_experimental_native_image_status {
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_OK = 0,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_INVALID_ARGUMENT = 1,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_FORMAT = 2,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_NOT_SUPPORTED = 3,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_TOO_MANY_SEGMENTS = 4,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERFLOW = 5,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_OVERLAP = 6,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_BAD_ENTRY = 7,
} zero_experimental_native_image_status_t;

typedef enum zero_experimental_native_image_protection {
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_R = 1,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RW = 3,
	ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX = 5,
} zero_experimental_native_image_protection_t;

typedef struct zero_experimental_native_image_policy {
	uint64_t virtual_address_min;
	uint64_t virtual_address_max;
	uint64_t page_size;
} zero_experimental_native_image_policy_t;

typedef struct zero_experimental_native_image_segment {
	uint64_t virtual_address;
	uint64_t memory_size;
	uint64_t data_offset;
	uint64_t data_size;
	uint32_t protection;
} zero_experimental_native_image_segment_t;

typedef struct zero_experimental_native_image {
	uint64_t entry_point;
	uint32_t segment_count;
	zero_experimental_native_image_segment_t
		segments[ZERO_EXPERIMENTAL_NATIVE_IMAGE_MAX_SEGMENTS];
} zero_experimental_native_image_t;

zero_experimental_native_image_status_t
zero_experimental_native_image_parse_wire_v1(const void *image,
	size_t image_size, const zero_experimental_native_image_policy_t *policy,
	zero_experimental_native_image_t *out_image);
