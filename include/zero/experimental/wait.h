#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>

#define ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE UINT64_C(0x7f000300)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL UINT64_C(0x7f000301)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT UINT64_C(0x7f000302)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE UINT64_C(0x7f000303)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT UINT64_C(0x7f000304)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_CREATE UINT64_C(0x7f000305)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_ADD UINT64_C(0x7f000306)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_DELETE UINT64_C(0x7f000307)
#define ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_WAIT UINT64_C(0x7f000308)

#define ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL ZERO_ABI_BIT(7)
#define ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT ZERO_ABI_BIT(8)
#define ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL \
		| ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_WAIT_WAITSET_MAX_CAPACITY 64U
#define ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_NONBLOCK ZERO_ABI_BIT(0)
#define ZERO_EXPERIMENTAL_WAIT_WAITSET_RESULT_MORE ZERO_ABI_BIT(0)

enum zero_experimental_wait_waitset_source_kind {
	ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_READABLE = 1,
	ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_WRITABLE = 2,
	ZERO_EXPERIMENTAL_WAIT_WAITSET_PROCESS_EXITED = 3,
};

typedef struct zero_experimental_wait_waitset_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint32_t capacity;
	uint32_t reserved1;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved2;
	uint64_t resource_domain;
} zero_experimental_wait_waitset_create_descriptor_t;

#define ZERO_EXPERIMENTAL_WAIT_WAITSET_CREATE_DESCRIPTOR_SIZE 48U

typedef struct zero_experimental_wait_waitset_add_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t registration_id;
	uint64_t source;
	uint16_t source_kind;
	uint16_t reserved1;
	uint32_t inline_length;
	uint16_t attachment_count;
	uint16_t reserved2;
	uint32_t reserved3;
	uint64_t slice_bytes;
	uint64_t reserved4;
} zero_experimental_wait_waitset_add_descriptor_t;

#define ZERO_EXPERIMENTAL_WAIT_WAITSET_ADD_DESCRIPTOR_SIZE 64U

typedef struct zero_experimental_wait_waitset_record {
	uint64_t registration_id;
	uint32_t flags;
	uint32_t reserved;
} zero_experimental_wait_waitset_record_t;

#define ZERO_EXPERIMENTAL_WAIT_WAITSET_RECORD_SIZE 16U

typedef struct zero_experimental_wait_waitset_wait_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t deadline_ns;
	uint64_t wait_token;
	uint64_t records_address;
	uint32_t record_capacity;
	uint32_t record_count;
	uint32_t result_flags;
	uint32_t reserved1;
	uint64_t reserved2;
} zero_experimental_wait_waitset_wait_descriptor_t;

#define ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_DESCRIPTOR_SIZE 64U

enum zero_experimental_wait_process_exit_reason {
	ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL = 1,
	ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED = 2,
	ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT = 3,
	ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_LAST_THREAD = 4,
	ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_CONSTRUCTION = 5,
};

#define ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE \
	ZERO_ABI_BIT(0)
#define ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_FAULT \
	ZERO_ABI_BIT(1)
#define ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_LAST_THREAD ZERO_ABI_BIT(2)
#define ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_OWNER_TEARDOWN ZERO_ABI_BIT(3)

typedef struct zero_experimental_wait_process_exit_record {
	uint32_t record_size;
	uint16_t record_version;
	uint16_t reason;
	uint32_t flags;
	uint32_t fault_vector;
	int64_t status;
	uint64_t process_identity;
	uint64_t winning_thread_identity;
	uint64_t timestamp_ns;
	uint64_t fault_address;
	uint64_t fault_instruction_pointer;
	uint64_t audit_cookie;
	uint64_t reserved;
} zero_experimental_wait_process_exit_record_t;

#define ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_SIZE 80U
#define ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION 1U
#define ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK ZERO_ABI_BIT(0)

typedef struct zero_experimental_wait_process_wait_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t deadline_ns;
	uint64_t wait_token;
	zero_experimental_wait_process_exit_record_t exit_record;
} zero_experimental_wait_process_wait_descriptor_t;

#define ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_DESCRIPTOR_SIZE 112U

typedef struct zero_experimental_wait_token_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved1;
} zero_experimental_wait_token_create_descriptor_t;

#define ZERO_EXPERIMENTAL_WAIT_TOKEN_CREATE_DESCRIPTOR_SIZE 32U

static_assert(sizeof(zero_experimental_wait_process_exit_record_t)
	== ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_SIZE);
static_assert(alignof(zero_experimental_wait_process_exit_record_t) == 8);
static_assert(offsetof(zero_experimental_wait_process_exit_record_t, reason) == 6);
static_assert(offsetof(zero_experimental_wait_process_exit_record_t, status) == 16);
static_assert(offsetof(zero_experimental_wait_process_exit_record_t,
	process_identity) == 24);
static_assert(offsetof(zero_experimental_wait_process_exit_record_t,
	timestamp_ns) == 40);
static_assert(offsetof(zero_experimental_wait_process_exit_record_t,
	fault_address) == 48);
static_assert(offsetof(zero_experimental_wait_process_exit_record_t,
	audit_cookie) == 64);
static_assert(sizeof(zero_experimental_wait_process_wait_descriptor_t)
	== ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_DESCRIPTOR_SIZE);
static_assert(alignof(zero_experimental_wait_process_wait_descriptor_t) == 8);
static_assert(offsetof(zero_experimental_wait_process_wait_descriptor_t,
	deadline_ns) == 16);
static_assert(offsetof(zero_experimental_wait_process_wait_descriptor_t,
	wait_token) == 24);
static_assert(offsetof(zero_experimental_wait_process_wait_descriptor_t,
	exit_record) == 32);
static_assert(sizeof(zero_experimental_wait_token_create_descriptor_t)
	== ZERO_EXPERIMENTAL_WAIT_TOKEN_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_wait_token_create_descriptor_t,
	rights) == 16);
static_assert(sizeof(zero_experimental_wait_waitset_create_descriptor_t)
	== ZERO_EXPERIMENTAL_WAIT_WAITSET_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_wait_waitset_create_descriptor_t,
	rights) == 24);
static_assert(offsetof(zero_experimental_wait_waitset_create_descriptor_t,
	resource_domain) == 40);
static_assert(sizeof(zero_experimental_wait_waitset_add_descriptor_t)
	== ZERO_EXPERIMENTAL_WAIT_WAITSET_ADD_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_wait_waitset_add_descriptor_t,
	registration_id) == 16);
static_assert(offsetof(zero_experimental_wait_waitset_add_descriptor_t,
	source_kind) == 32);
static_assert(offsetof(zero_experimental_wait_waitset_add_descriptor_t,
	slice_bytes) == 48);
static_assert(sizeof(zero_experimental_wait_waitset_record_t)
	== ZERO_EXPERIMENTAL_WAIT_WAITSET_RECORD_SIZE);
static_assert(sizeof(zero_experimental_wait_waitset_wait_descriptor_t)
	== ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_wait_waitset_wait_descriptor_t,
	deadline_ns) == 16);
static_assert(offsetof(zero_experimental_wait_waitset_wait_descriptor_t,
	records_address) == 32);
static_assert(offsetof(zero_experimental_wait_waitset_wait_descriptor_t,
	result_flags) == 48);
