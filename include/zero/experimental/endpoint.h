#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>

#define ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE UINT64_C(0x7f000500)
#define ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND UINT64_C(0x7f000501)
#define ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE UINT64_C(0x7f000502)
#define ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN UINT64_C(0x7f000503)
#define ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT UINT64_C(0x7f000504)

#define ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND ZERO_ABI_BIT(32)
#define ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE ZERO_ABI_BIT(33)
#define ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN ZERO_ABI_BIT(34)
#define ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT ZERO_ABI_BIT(35)
#define ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_SUBMIT ZERO_ABI_BIT(9)
#define ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE ZERO_ABI_BIT(10)
#define ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND \
		| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE \
		| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN \
		| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT \
		| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_SUBMIT \
		| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT ZERO_ABI_BIT(0)
#define ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_SEND ZERO_ABI_BIT(0)
#define ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_RECEIVE ZERO_ABI_BIT(1)

enum zero_experimental_endpoint_lifecycle {
	ZERO_EXPERIMENTAL_ENDPOINT_LIFECYCLE_LIVE = 1,
	ZERO_EXPERIMENTAL_ENDPOINT_LIFECYCLE_CLOSING = 2,
	ZERO_EXPERIMENTAL_ENDPOINT_LIFECYCLE_DEAD = 3,
};

#define ZERO_EXPERIMENTAL_ENDPOINT_STATE_SEND_CLOSED ZERO_ABI_BIT(0)
#define ZERO_EXPERIMENTAL_ENDPOINT_STATE_RECEIVE_CLOSED ZERO_ABI_BIT(1)
#define ZERO_EXPERIMENTAL_ENDPOINT_STATE_DRAIN_PENDING ZERO_ABI_BIT(2)
#define ZERO_EXPERIMENTAL_ENDPOINT_STATE_DISCARD_COMPLETED ZERO_ABI_BIT(3)
#define ZERO_EXPERIMENTAL_ENDPOINT_STATE_OWNER_DEATH_TRIGGERED ZERO_ABI_BIT(4)

enum zero_experimental_endpoint_attachment_operation {
	ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_COPY = 1,
	ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_MOVE = 2,
};

typedef struct zero_experimental_endpoint_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint32_t queue_depth;
	uint32_t maximum_inline_bytes;
	uint16_t maximum_attachments;
	uint16_t reserved1;
	uint32_t maximum_queued_inline_bytes;
	uint64_t maximum_queued_slice_bytes;
	uint64_t maximum_slice_bytes_per_message;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved2;
	uint64_t resource_domain;
	uint64_t lifetime_owner_process;
} zero_experimental_endpoint_create_descriptor_t;

#define ZERO_EXPERIMENTAL_ENDPOINT_CREATE_DESCRIPTOR_SIZE 80U

typedef struct zero_experimental_endpoint_send_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t deadline_ns;
	uint64_t wait_token;
	uint64_t transaction_tag;
	uint64_t user_cookie;
	uint32_t opcode;
	uint32_t message_flags;
	uint32_t inline_length;
	uint16_t attachment_count;
	uint16_t reserved1;
	uint32_t attachments_offset;
	uint32_t inline_offset;
	uint64_t reserved2;
} zero_experimental_endpoint_send_descriptor_t;

#define ZERO_EXPERIMENTAL_ENDPOINT_SEND_DESCRIPTOR_SIZE 80U

typedef struct zero_experimental_endpoint_attachment {
	uint64_t source;
	uint64_t rights;
	uint32_t capability_flags;
	uint16_t operation;
	uint16_t expected_object_type;
	uint64_t reserved;
} zero_experimental_endpoint_attachment_t;

#define ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_SIZE 32U

typedef struct zero_experimental_endpoint_receive_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t deadline_ns;
	uint64_t wait_token;
	uint32_t inline_capacity;
	uint16_t attachment_capacity;
	uint16_t reserved1;
	uint32_t attachments_offset;
	uint32_t inline_offset;
	uint64_t transaction_tag;
	uint64_t user_cookie;
	uint32_t opcode;
	uint32_t message_flags;
	uint32_t inline_length;
	uint16_t attachment_count;
	uint16_t result_flags;
	uint32_t required_size;
	uint32_t reserved2;
} zero_experimental_endpoint_receive_descriptor_t;

#define ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE 88U

typedef struct zero_experimental_endpoint_attachment_result {
	uint64_t handle;
	uint64_t rights;
	uint16_t object_type;
	uint16_t flags;
	uint32_t reserved;
} zero_experimental_endpoint_attachment_result_t;

#define ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_RESULT_SIZE 24U

typedef struct zero_experimental_endpoint_inspect_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint16_t lifecycle;
	uint16_t state_flags;
	uint32_t reserved1;
	uint32_t queue_count;
	uint32_t queue_depth;
	uint64_t queued_inline_bytes;
	uint64_t queued_slice_bytes;
	uint32_t send_waiter_count;
	uint32_t receive_waiter_count;
	uint64_t state_sequence;
} zero_experimental_endpoint_inspect_descriptor_t;

#define ZERO_EXPERIMENTAL_ENDPOINT_INSPECT_DESCRIPTOR_SIZE 64U

static_assert(sizeof(zero_experimental_endpoint_create_descriptor_t)
	== ZERO_EXPERIMENTAL_ENDPOINT_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_endpoint_create_descriptor_t,
	queue_depth) == 16);
static_assert(offsetof(zero_experimental_endpoint_create_descriptor_t,
	rights) == 48);
static_assert(offsetof(zero_experimental_endpoint_create_descriptor_t,
	resource_domain) == 64);
static_assert(sizeof(zero_experimental_endpoint_send_descriptor_t)
	== ZERO_EXPERIMENTAL_ENDPOINT_SEND_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_endpoint_send_descriptor_t,
	deadline_ns) == 16);
static_assert(offsetof(zero_experimental_endpoint_send_descriptor_t,
	attachments_offset) == 64);
static_assert(sizeof(zero_experimental_endpoint_attachment_t)
	== ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_SIZE);
static_assert(offsetof(zero_experimental_endpoint_attachment_t, operation) == 20);
static_assert(sizeof(zero_experimental_endpoint_receive_descriptor_t)
	== ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_endpoint_receive_descriptor_t,
	inline_capacity) == 32);
static_assert(offsetof(zero_experimental_endpoint_receive_descriptor_t,
	transaction_tag) == 48);
static_assert(offsetof(zero_experimental_endpoint_receive_descriptor_t,
	required_size) == 80);
static_assert(sizeof(zero_experimental_endpoint_attachment_result_t)
	== ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_RESULT_SIZE);
static_assert(offsetof(zero_experimental_endpoint_attachment_result_t,
	object_type) == 16);
static_assert(sizeof(zero_experimental_endpoint_inspect_descriptor_t)
	== ZERO_EXPERIMENTAL_ENDPOINT_INSPECT_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_endpoint_inspect_descriptor_t,
	lifecycle) == 16);
static_assert(offsetof(zero_experimental_endpoint_inspect_descriptor_t,
	state_sequence) == 56);
