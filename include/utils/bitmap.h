#pragma once

typedef struct  {
	size_t size;
	uint8_t data[0];
} bitmap_t;

#define BITMAP_DATASIZE(size) (((size) >> 3) + !!((size) & 7))
#define BITMAP_SIZE(size) (sizeof(bitmap_t) + BITMAP_DATASIZE(size))

int bitmap_set(bitmap_t *bitmap, size_t index, size_t count, bool value);
int bitmap_is_any_set_as(bitmap_t *bitmap, size_t index, size_t count, bool value);
int bitmap_is_all_set_as(bitmap_t *bitmap, size_t index, size_t count, bool value);