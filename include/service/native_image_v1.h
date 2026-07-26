#pragma once

#include <stddef.h>
#include <stdint.h>

#define NATIVE_IMAGE_V1_MAGIC 0x56494e5aU
#define NATIVE_IMAGE_V1_VERSION 1U
#define NATIVE_IMAGE_V1_HEADER_SIZE 40U
#define NATIVE_IMAGE_V1_SEGMENT_RECORD_SIZE 40U
#define NATIVE_IMAGE_V1_MAX_SEGMENTS 8U

typedef enum native_image_v1_status {
	NATIVE_IMAGE_V1_OK = 0,
	NATIVE_IMAGE_V1_INVALID_ARGUMENT = 1,
	NATIVE_IMAGE_V1_BAD_FORMAT = 2,
	NATIVE_IMAGE_V1_NOT_SUPPORTED = 3,
	NATIVE_IMAGE_V1_TOO_MANY_SEGMENTS = 4,
	NATIVE_IMAGE_V1_OVERFLOW = 5,
	NATIVE_IMAGE_V1_OVERLAP = 6,
	NATIVE_IMAGE_V1_BAD_ENTRY = 7,
} native_image_v1_status_t;

typedef enum native_image_v1_protection {
	NATIVE_IMAGE_V1_PROT_R = 1,
	NATIVE_IMAGE_V1_PROT_RW = 3,
	NATIVE_IMAGE_V1_PROT_RX = 5,
} native_image_v1_protection_t;

typedef struct native_image_v1_policy {
	uint64_t virtual_address_min;
	uint64_t virtual_address_max;
	uint64_t page_size;
} native_image_v1_policy_t;

typedef struct native_image_v1_segment {
	uint64_t virtual_address;
	uint64_t memory_size;
	uint64_t data_offset;
	uint64_t data_size;
	uint32_t protection;
} native_image_v1_segment_t;

typedef struct native_image_v1 {
	uint64_t entry_point;
	uint32_t segment_count;
	native_image_v1_segment_t segments[NATIVE_IMAGE_V1_MAX_SEGMENTS];
} native_image_v1_t;

native_image_v1_status_t native_image_v1_parse(const void *image,
	size_t image_size, const native_image_v1_policy_t *policy,
	native_image_v1_t *out_image);
