#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>

#define ZERO_EXPERIMENTAL_CALL_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_CALL_SYSCALL_SUBMIT UINT64_C(0x7f000600)
#define ZERO_EXPERIMENTAL_CALL_SYSCALL_RECEIVE UINT64_C(0x7f000601)
#define ZERO_EXPERIMENTAL_CALL_SYSCALL_REPLY UINT64_C(0x7f000602)
#define ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ UINT64_C(0x7f000603)
#define ZERO_EXPERIMENTAL_CALL_SYSCALL_CANCEL UINT64_C(0x7f000604)

#define ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_READ ZERO_ABI_BIT(7)
#define ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_CANCEL ZERO_ABI_BIT(8)
#define ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_REPLY ZERO_ABI_BIT(9)
#define ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_READ \
		| ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_CANCEL | CAP_RIGHT_CLOSE)
#define ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_REPLY | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_CALL_MAX_INLINE_BYTES 256U

enum zero_experimental_call_terminal {
	ZERO_EXPERIMENTAL_CALL_TERMINAL_REPLIED = 1,
	ZERO_EXPERIMENTAL_CALL_TERMINAL_CANCELED = 2,
	ZERO_EXPERIMENTAL_CALL_TERMINAL_TIMED_OUT = 3,
	ZERO_EXPERIMENTAL_CALL_TERMINAL_SERVER_DEAD = 4,
	ZERO_EXPERIMENTAL_CALL_TERMINAL_SERVER_DROPPED = 5,
};

typedef struct zero_experimental_call_submit_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t deadline_ns;
	uint64_t user_cookie;
	uint32_t opcode;
	uint32_t request_flags;
	uint32_t inline_length;
	uint32_t inline_offset;
	uint64_t reserved1[2];
} zero_experimental_call_submit_descriptor_t;

#define ZERO_EXPERIMENTAL_CALL_SUBMIT_DESCRIPTOR_SIZE 64U

typedef struct zero_experimental_call_receive_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint32_t inline_capacity;
	uint32_t inline_offset;
	uint64_t user_cookie;
	uint64_t reply_handle;
	uint32_t opcode;
	uint32_t request_flags;
	uint32_t inline_length;
	uint32_t required_size;
	uint64_t reserved1;
} zero_experimental_call_receive_descriptor_t;

#define ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE 64U

typedef struct zero_experimental_call_reply_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	int64_t status;
	uint32_t inline_length;
	uint32_t inline_offset;
	uint64_t reserved1[2];
} zero_experimental_call_reply_descriptor_t;

#define ZERO_EXPERIMENTAL_CALL_REPLY_DESCRIPTOR_SIZE 48U

typedef struct zero_experimental_call_completion_read_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint32_t inline_capacity;
	uint32_t inline_offset;
	uint32_t terminal;
	int32_t error;
	int64_t status;
	uint32_t inline_length;
	uint32_t required_size;
	uint64_t reserved1[2];
} zero_experimental_call_completion_read_descriptor_t;

#define ZERO_EXPERIMENTAL_CALL_COMPLETION_READ_DESCRIPTOR_SIZE 64U

static_assert(sizeof(zero_experimental_call_submit_descriptor_t)
	== ZERO_EXPERIMENTAL_CALL_SUBMIT_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_call_submit_descriptor_t,
	deadline_ns) == 16);
static_assert(offsetof(zero_experimental_call_submit_descriptor_t,
	inline_offset) == 44);
static_assert(sizeof(zero_experimental_call_receive_descriptor_t)
	== ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_call_receive_descriptor_t,
	reply_handle) == 32);
static_assert(sizeof(zero_experimental_call_reply_descriptor_t)
	== ZERO_EXPERIMENTAL_CALL_REPLY_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_call_reply_descriptor_t,
	status) == 16);
static_assert(sizeof(zero_experimental_call_completion_read_descriptor_t)
	== ZERO_EXPERIMENTAL_CALL_COMPLETION_READ_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_call_completion_read_descriptor_t,
	terminal) == 24);
