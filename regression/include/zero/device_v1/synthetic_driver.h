#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Device V1 driver protocol is private regression ABI"
#endif

#include <stddef.h>
#include <stdint.h>

#define ZERO_SYNTHETIC_DRIVER_V1_BOOTSTRAP_MAGIC 0x5a534442U
#define ZERO_SYNTHETIC_DRIVER_V1_MESSAGE_MAGIC 0x5a534450U
#define ZERO_SYNTHETIC_DRIVER_V1_VERSION 1U
#define ZERO_SYNTHETIC_DRIVER_V1_BOOTSTRAP_SIZE 72U
#define ZERO_SYNTHETIC_DRIVER_V1_MESSAGE_SIZE 64U
#define ZERO_SYNTHETIC_DRIVER_V1_SYNTHETIC_RESOURCE_BOOTSTRAP_TAG 40U

/*
 * Before start, the launcher installs command_receive, reply_send, and a
 * synthetic device resource, patching each handle into this bootstrap with its
 * spawn bootstrap_tag. Installed branches must be revocable. After process
 * exit, the launcher revokes and closes the branches before starting the next
 * generation. Wire generation checks supplement, but do not replace,
 * capability revocation.
 */
typedef struct zero_synthetic_driver_v1_bootstrap {
	uint32_t magic;
	uint16_t version;
	uint16_t flags;
	uint32_t size;
	uint32_t reserved0;
	uint64_t generation;
	uint64_t command_receive;
	uint64_t reply_send;
	uint64_t synthetic_resource;
	uint64_t irq_resource;
	uint32_t resource_type;
	uint32_t resource_length;
	uint64_t resource_base;
} zero_synthetic_driver_v1_bootstrap_t;

enum zero_synthetic_driver_v1_opcode {
	ZERO_SYNTHETIC_DRIVER_V1_WRITE_REGISTER = 2,
	ZERO_SYNTHETIC_DRIVER_V1_READ_REGISTER = 3,
	ZERO_SYNTHETIC_DRIVER_V1_WAIT_NOTIFICATION = 4,
	ZERO_SYNTHETIC_DRIVER_V1_EXIT = 5,
	ZERO_SYNTHETIC_DRIVER_V1_ACK_NOTIFICATION = 6,
	ZERO_SYNTHETIC_DRIVER_V1_READY = 0x8001,
	ZERO_SYNTHETIC_DRIVER_V1_RESULT = 0x8002,
	ZERO_SYNTHETIC_DRIVER_V1_ACK = 0x8003,
	ZERO_SYNTHETIC_DRIVER_V1_ERROR = 0x80ff,
};

typedef struct zero_synthetic_driver_v1_message {
	uint32_t magic;
	uint16_t version;
	uint16_t opcode;
	uint32_t size;
	uint32_t flags;
	uint64_t generation;
	uint64_t request_id;
	union {
		struct {
			uint64_t offset;
			uint64_t value;
			uint32_t width;
			uint32_t reserved0;
			uint64_t reserved1;
		} register_access;
		struct {
			uint64_t sequence;
			uint64_t value;
			uint64_t reserved[2];
		} notification;
		struct {
			int64_t status;
			uint64_t value;
			uint64_t sequence;
			uint64_t reserved;
		} result;
		struct {
			uint64_t status;
			uint64_t reserved[3];
		} exit;
	} payload;
} zero_synthetic_driver_v1_message_t;

static_assert(sizeof(zero_synthetic_driver_v1_bootstrap_t)
	== ZERO_SYNTHETIC_DRIVER_V1_BOOTSTRAP_SIZE);
static_assert(alignof(zero_synthetic_driver_v1_bootstrap_t) == 8);
static_assert(offsetof(zero_synthetic_driver_v1_bootstrap_t,
	command_receive) == 24);
static_assert(offsetof(zero_synthetic_driver_v1_bootstrap_t, reply_send) == 32);
static_assert(offsetof(zero_synthetic_driver_v1_bootstrap_t,
	synthetic_resource)
	== ZERO_SYNTHETIC_DRIVER_V1_SYNTHETIC_RESOURCE_BOOTSTRAP_TAG);
static_assert(offsetof(zero_synthetic_driver_v1_bootstrap_t, irq_resource) == 48);
static_assert(sizeof(zero_synthetic_driver_v1_message_t)
	== ZERO_SYNTHETIC_DRIVER_V1_MESSAGE_SIZE);
static_assert(alignof(zero_synthetic_driver_v1_message_t) == 8);
static_assert(offsetof(zero_synthetic_driver_v1_message_t, payload) == 32);
