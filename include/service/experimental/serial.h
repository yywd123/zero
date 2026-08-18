#pragma once

#include <stddef.h>
#include <stdint.h>

#define ZERO_EXPERIMENTAL_SERIAL_TX_V1_MAGIC 0x5854535aU
#define ZERO_EXPERIMENTAL_SERIAL_TX_V1_VERSION 1U
#define ZERO_EXPERIMENTAL_SERIAL_TX_V1_OPCODE 1U
#define ZERO_EXPERIMENTAL_SERIAL_TX_V1_MAX_PAYLOAD 16U

typedef struct zero_experimental_serial_tx_v1_header {
	uint32_t magic;
	uint16_t version;
	uint16_t flags;
	uint32_t payload_length;
	uint32_t reserved;
} zero_experimental_serial_tx_v1_header_t;

static_assert(sizeof(zero_experimental_serial_tx_v1_header_t) == 16);
static_assert(offsetof(zero_experimental_serial_tx_v1_header_t, magic) == 0);
static_assert(offsetof(zero_experimental_serial_tx_v1_header_t, version) == 4);
static_assert(offsetof(zero_experimental_serial_tx_v1_header_t, flags) == 6);
static_assert(offsetof(zero_experimental_serial_tx_v1_header_t, payload_length) == 8);
static_assert(offsetof(zero_experimental_serial_tx_v1_header_t, reserved) == 12);
