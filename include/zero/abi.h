#pragma once

#include <stddef.h>
#include <stdint.h>

#define ZERO_ABI_BIT(n) (UINT64_C(1) << (n))

#define CAP_RIGHT_MEMORY_MAP     ZERO_ABI_BIT(0)
#define CAP_RIGHT_MEMORY_PROTECT ZERO_ABI_BIT(1)
#define CAP_RIGHT_MEMORY_SEAL    ZERO_ABI_BIT(2)
#define CAP_RIGHT_DUPLICATE      ZERO_ABI_BIT(3)
#define CAP_RIGHT_TRANSFER       ZERO_ABI_BIT(4)
#define CAP_RIGHT_CLOSE          ZERO_ABI_BIT(5)
#define CAP_RIGHT_REVOKE         ZERO_ABI_BIT(6)
#define CAP_RIGHT_MEMORY_CREATE_SLICE ZERO_ABI_BIT(7)
#define CAP_RIGHT_PROCESS_CREATE_THREAD ZERO_ABI_BIT(16)
#define CAP_RIGHT_PROCESS_MAP_MEMORY    ZERO_ABI_BIT(17)
#define CAP_RIGHT_PROCESS_START_RESERVED ZERO_ABI_BIT(18)
#define CAP_RIGHT_PROCESS_TERMINATE     ZERO_ABI_BIT(19)
#define CAP_RIGHT_PROCESS_INSPECT       ZERO_ABI_BIT(20)
#define CAP_RIGHT_PROCESS_INSTALL_CAPABILITY ZERO_ABI_BIT(21)
#define CAP_RIGHT_THREAD_START      ZERO_ABI_BIT(24)
#define CAP_RIGHT_THREAD_SUSPEND    ZERO_ABI_BIT(25)
#define CAP_RIGHT_THREAD_TERMINATE  ZERO_ABI_BIT(26)
#define CAP_RIGHT_THREAD_INSPECT    ZERO_ABI_BIT(27)
#define CAP_RIGHT_ENDPOINT_SEND     ZERO_ABI_BIT(32)
#define CAP_RIGHT_ENDPOINT_RECEIVE  ZERO_ABI_BIT(33)
#define CAP_RIGHT_ENDPOINT_SHUTDOWN ZERO_ABI_BIT(34)
#define CAP_RIGHT_ENDPOINT_INSPECT  ZERO_ABI_BIT(35)
#define CAP_RIGHT_WAIT_BIND         ZERO_ABI_BIT(36)
#define CAP_RIGHT_WAIT_CANCEL       ZERO_ABI_BIT(37)
#define CAP_RIGHT_PROCESS_WAIT      ZERO_ABI_BIT(38)
#define CAP_RIGHT_RESOURCE_DOMAIN_CREATE_CHILD ZERO_ABI_BIT(39)
#define CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS ZERO_ABI_BIT(40)
#define CAP_RIGHT_RESOURCE_DOMAIN_CREATE_ENDPOINT ZERO_ABI_BIT(41)
#define CAP_RIGHT_PROCESS_BIND_LIFETIME ZERO_ABI_BIT(42)

#define CAP_RIGHT_PROCESS_ALL \
	(CAP_RIGHT_PROCESS_CREATE_THREAD | CAP_RIGHT_PROCESS_MAP_MEMORY \
		| CAP_RIGHT_PROCESS_TERMINATE | CAP_RIGHT_PROCESS_INSPECT \
		| CAP_RIGHT_PROCESS_INSTALL_CAPABILITY | CAP_RIGHT_PROCESS_WAIT \
		| CAP_RIGHT_PROCESS_BIND_LIFETIME | CAP_RIGHT_DUPLICATE \
		| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE)
#define CAP_RIGHT_THREAD_ALL \
	(CAP_RIGHT_THREAD_START | CAP_RIGHT_THREAD_SUSPEND \
		| CAP_RIGHT_THREAD_TERMINATE | CAP_RIGHT_THREAD_INSPECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_MEMORY_OBJECT_ALL \
	(CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL \
		| CAP_RIGHT_MEMORY_CREATE_SLICE \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_MEMORY_SLICE_ALL \
	(CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_ENDPOINT_ALL \
	(CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_RECEIVE \
		| CAP_RIGHT_ENDPOINT_SHUTDOWN | CAP_RIGHT_ENDPOINT_INSPECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_WAIT_TOKEN_ALL \
	(CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_RESOURCE_DOMAIN_ALL \
	(CAP_RIGHT_RESOURCE_DOMAIN_CREATE_CHILD \
		| CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS \
		| CAP_RIGHT_RESOURCE_DOMAIN_CREATE_ENDPOINT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_MEMORY_ALL CAP_RIGHT_MEMORY_OBJECT_ALL

#define CAP_ENTRY_TRANSFERABLE ZERO_ABI_BIT(0)
#define CAP_ENTRY_DELEGATABLE  ZERO_ABI_BIT(1)
#define CAP_ENTRY_REVOCABLE    ZERO_ABI_BIT(2)
#define CAP_ENTRY_FLAGS_MASK \
	(CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE)

#define MEMORY_PROT_READ  ZERO_ABI_BIT(0)
#define MEMORY_PROT_WRITE ZERO_ABI_BIT(1)
#define MEMORY_PROT_EXEC  ZERO_ABI_BIT(2)

#define MEMORY_SEAL_NO_WRITE  ZERO_ABI_BIT(0)
#define MEMORY_SEAL_EXEC_FINAL ZERO_ABI_BIT(1)

#define ZERO_PRODUCTION_BOOTSTRAP_V1_MAGIC 0x5a425354U
#define ZERO_PRODUCTION_BOOTSTRAP_V1_VERSION 1U
#define ZERO_PRODUCTION_BOOTSTRAP_V1_SIZE 128U
#define ZERO_PAGE_SIZE 4096ULL
#define ZERO_USER_VADDR_MIN 0x0000000000010000ULL
#define ZERO_USER_VADDR_MAX 0x00007fffffe00000ULL

typedef struct zero_production_bootstrap_v1 {
	uint32_t magic;
	uint16_t version;
	uint16_t flags;
	uint32_t size;
	uint32_t reserved0;
	uint64_t process_self;
	uint64_t thread_self;
	uint64_t root_resource_domain;
	uint64_t reserved_authority0;
	uint64_t boot_timestamp_ns;
	uint64_t boot_generation;
	uint64_t page_size;
	uint64_t user_vaddr_min;
	uint64_t user_vaddr_max;
	uint64_t audit_cookie;
	uint64_t reserved1[4];
} zero_production_bootstrap_v1_t;

static_assert(sizeof(zero_production_bootstrap_v1_t)
	== ZERO_PRODUCTION_BOOTSTRAP_V1_SIZE);
static_assert(alignof(zero_production_bootstrap_v1_t) == 8);
static_assert(offsetof(zero_production_bootstrap_v1_t, process_self) == 16);
static_assert(offsetof(zero_production_bootstrap_v1_t, thread_self) == 24);
static_assert(offsetof(zero_production_bootstrap_v1_t,
	root_resource_domain) == 32);
static_assert(offsetof(zero_production_bootstrap_v1_t,
	reserved_authority0) == 40);
static_assert(offsetof(zero_production_bootstrap_v1_t,
	boot_timestamp_ns) == 48);
static_assert(offsetof(zero_production_bootstrap_v1_t,
	boot_generation) == 56);
static_assert(offsetof(zero_production_bootstrap_v1_t, page_size) == 64);
static_assert(offsetof(zero_production_bootstrap_v1_t, user_vaddr_min) == 72);
static_assert(offsetof(zero_production_bootstrap_v1_t, user_vaddr_max) == 80);
static_assert(offsetof(zero_production_bootstrap_v1_t, audit_cookie) == 88);
static_assert(offsetof(zero_production_bootstrap_v1_t, reserved1) == 96);

/* Descriptor versions are independent from the stable syscall namespace. */
#define SYSCALL_ABI_VERSION 1U
#define SYSCALL_DESCRIPTOR_MAX_SIZE 4096U

enum syscall_number {
	SYSCALL_DEBUG_WRITE = 0,
	SYSCALL_THREAD_YIELD = 1,
	SYSCALL_THREAD_EXIT = 2,
	SYSCALL_PROCESS_EXIT = 3,
	SYSCALL_CAP_CLOSE = 4,
	SYSCALL_CAP_DUPLICATE = 5,
	SYSCALL_CAP_REVOKE = 6,
	SYSCALL_MEMORY_CREATE = 7,
	SYSCALL_MEMORY_MAP = 8,
	SYSCALL_PROCESS_CREATE = 9,
	SYSCALL_PROCESS_START = 10,
	SYSCALL_THREAD_CREATE = 11,
	SYSCALL_THREAD_START = 12,
	SYSCALL_THREAD_SUSPEND = 13,
	SYSCALL_THREAD_RESUME = 14,
	SYSCALL_MEMORY_UNMAP = 15,
	SYSCALL_MEMORY_PROTECT = 16,
	SYSCALL_MEMORY_SEAL = 17,
	SYSCALL_CAP_DERIVE = 18,
	SYSCALL_CAP_MOVE = 19,
	SYSCALL_MEMORY_MAP_PROCESS = 20,
	SYSCALL_PROCESS_TERMINATE = 21,
	SYSCALL_PROCESS_INSPECT = 22,
	SYSCALL_THREAD_TERMINATE = 23,
	SYSCALL_THREAD_INSPECT = 24,
	SYSCALL_MEMORY_SLICE_CREATE = 25,
	SYSCALL_ENDPOINT_CREATE = 26,
	SYSCALL_ENDPOINT_SEND = 27,
	SYSCALL_ENDPOINT_RECEIVE = 28,
	SYSCALL_ENDPOINT_SHUTDOWN = 29,
	SYSCALL_ENDPOINT_INSPECT = 30,
	SYSCALL_WAIT_TOKEN_CREATE = 31,
	SYSCALL_WAIT_CANCEL = 32,
	SYSCALL_FUTEX_WAIT = 33,
	SYSCALL_FUTEX_WAKE = 34,
	SYSCALL_RESOURCE_DOMAIN_CREATE = 35,
	SYSCALL_PROCESS_CREATE_V2 = 36,
	SYSCALL_PROCESS_WAIT = 37,
	SYSCALL_CLOCK_MONOTONIC = 38,
	SYSCALL_PROCESS_INSPECT_V2 = 39,
};

enum syscall_process_state {
	SYSCALL_PROCESS_STATE_INERT = 1,
	SYSCALL_PROCESS_STATE_ACTIVE = 2,
	SYSCALL_PROCESS_STATE_TERMINATING = 3,
	SYSCALL_PROCESS_STATE_EXITED = 4,
};

enum syscall_thread_state {
	SYSCALL_THREAD_STATE_INERT = 1,
	SYSCALL_THREAD_STATE_RUNNABLE = 2,
	SYSCALL_THREAD_STATE_RUNNING = 3,
	SYSCALL_THREAD_STATE_BLOCKED = 4,
	SYSCALL_THREAD_STATE_SUSPENDED = 5,
	SYSCALL_THREAD_STATE_EXITED = 6,
};

typedef struct syscall_process_inspect_v2_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint32_t state;
	uint32_t reserved1;
	uint64_t process_identity;
	uint64_t audit_cookie;
	uint64_t reserved2[3];
} syscall_process_inspect_v2_descriptor_t;

#define SYSCALL_PROCESS_INSPECT_V2_DESCRIPTOR_V1_SIZE 64U
#define SYSCALL_PROCESS_INSPECT_V2_DESCRIPTOR_VERSION 1U

static_assert(sizeof(syscall_process_inspect_v2_descriptor_t)
	== SYSCALL_PROCESS_INSPECT_V2_DESCRIPTOR_V1_SIZE);
static_assert(alignof(syscall_process_inspect_v2_descriptor_t) == 8);
static_assert(offsetof(syscall_process_inspect_v2_descriptor_t, state) == 16);
static_assert(offsetof(syscall_process_inspect_v2_descriptor_t,
	process_identity) == 24);
static_assert(offsetof(syscall_process_inspect_v2_descriptor_t,
	audit_cookie) == 32);
static_assert(offsetof(syscall_process_inspect_v2_descriptor_t, reserved2)
	== 40);

enum syscall_error_number {
	SYSCALL_EPERM = 1,
	SYSCALL_ENOENT = 2,
	SYSCALL_ESRCH = 3,
	SYSCALL_EIO = 5,
	SYSCALL_E2BIG = 7,
	SYSCALL_EBADF = 9,
	SYSCALL_EAGAIN = 11,
	SYSCALL_ENOMEM = 12,
	SYSCALL_EFAULT = 14,
	SYSCALL_EBUSY = 16,
	SYSCALL_EEXIST = 17,
	SYSCALL_EINVAL = 22,
	SYSCALL_ENOSPC = 28,
	SYSCALL_EPIPE = 32,
	SYSCALL_ERANGE = 34,
	SYSCALL_EDEADLK = 35,
	SYSCALL_ENOSYS = 38,
	SYSCALL_ELOOP = 40,
	SYSCALL_ENOTSUP = 95,
	SYSCALL_EPROTONOSUPPORT = 93,
	SYSCALL_EOVERFLOW = 75,
	SYSCALL_EMSGSIZE = 90,
	SYSCALL_EALREADY = 114,
	SYSCALL_ESTALE = 116,
	SYSCALL_EDQUOT = 122,
	SYSCALL_ECANCELED = 125,
	SYSCALL_EKEYREVOKED = 128,
	SYSCALL_ETIMEDOUT = 110,
};

typedef struct syscall_thread_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t process;
	uint64_t instruction_pointer;
	uint64_t stack_pointer;
	uint64_t stack_base;
	uint64_t stack_size;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved1;
	uint64_t initial_argument0;
	uint64_t initial_argument1;
	uint64_t fs_base;
} syscall_thread_create_descriptor_t;

#define SYSCALL_THREAD_CREATE_DESCRIPTOR_V1_SIZE 72U
#define SYSCALL_THREAD_CREATE_DESCRIPTOR_V2_SIZE 96U
#define SYSCALL_THREAD_CREATE_DESCRIPTOR_VERSION_V1 1U
#define SYSCALL_THREAD_CREATE_DESCRIPTOR_VERSION_V2 2U

static_assert(sizeof(syscall_thread_create_descriptor_t)
	== SYSCALL_THREAD_CREATE_DESCRIPTOR_V2_SIZE);
static_assert(alignof(syscall_thread_create_descriptor_t) == 8);
static_assert(offsetof(syscall_thread_create_descriptor_t, process) == 16);
static_assert(offsetof(syscall_thread_create_descriptor_t, rights) == 56);

typedef struct syscall_resource_domain_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t parent_domain;
	uint64_t child_domain_quota;
	uint64_t process_quota;
	uint64_t thread_quota;
	uint64_t cap_entry_quota;
	uint64_t committed_page_quota;
	uint64_t endpoint_fixed_byte_quota;
	uint64_t queued_message_byte_quota;
	uint64_t waiter_quota;
	uint64_t deadline_quota;
	uint64_t futex_registration_quota;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved1;
	uint64_t audit_cookie;
	uint64_t reserved2;
} syscall_resource_domain_create_descriptor_t;

#define SYSCALL_RESOURCE_DOMAIN_CREATE_DESCRIPTOR_V1_SIZE 136U

typedef struct syscall_process_create_v2_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t resource_domain;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t process_policy_flags;
	uint64_t audit_cookie;
	uint64_t abi_identity;
	uint64_t reserved1;
} syscall_process_create_v2_descriptor_t;

#define SYSCALL_PROCESS_CREATE_V2_DESCRIPTOR_V1_SIZE 64U
#define SYSCALL_ABI_IDENTITY_ZERO_NATIVE 1U

static_assert(sizeof(syscall_resource_domain_create_descriptor_t) == 136);
static_assert(alignof(syscall_resource_domain_create_descriptor_t) == 8);
static_assert(offsetof(syscall_resource_domain_create_descriptor_t,
	parent_domain) == 16);
static_assert(offsetof(syscall_resource_domain_create_descriptor_t, rights)
	== 104);
static_assert(offsetof(syscall_resource_domain_create_descriptor_t,
	audit_cookie) == 120);
static_assert(sizeof(syscall_process_create_v2_descriptor_t) == 64);
static_assert(alignof(syscall_process_create_v2_descriptor_t) == 8);
static_assert(offsetof(syscall_process_create_v2_descriptor_t,
	resource_domain) == 16);
static_assert(offsetof(syscall_process_create_v2_descriptor_t, rights) == 24);
static_assert(offsetof(syscall_process_create_v2_descriptor_t, abi_identity)
	== 48);
static_assert(offsetof(syscall_thread_create_descriptor_t, initial_argument0) == 72);
static_assert(offsetof(syscall_thread_create_descriptor_t, fs_base) == 88);

enum syscall_process_exit_reason {
	SYSCALL_PROCESS_EXIT_REASON_NORMAL = 1,
	SYSCALL_PROCESS_EXIT_REASON_TERMINATED = 2,
	SYSCALL_PROCESS_EXIT_REASON_USER_FAULT = 3,
	SYSCALL_PROCESS_EXIT_REASON_LAST_THREAD = 4,
	SYSCALL_PROCESS_EXIT_REASON_CONSTRUCTION = 5,
};

#define SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE ZERO_ABI_BIT(0)
#define SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_FAULT     ZERO_ABI_BIT(1)
#define SYSCALL_PROCESS_EXIT_FLAG_LAST_THREAD         ZERO_ABI_BIT(2)
#define SYSCALL_PROCESS_EXIT_FLAG_OWNER_TEARDOWN      ZERO_ABI_BIT(3)

typedef struct syscall_process_exit_record {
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
} syscall_process_exit_record_t;

#define SYSCALL_PROCESS_EXIT_RECORD_V1_SIZE 80U
#define SYSCALL_PROCESS_EXIT_RECORD_VERSION 1U
#define SYSCALL_PROCESS_WAIT_NONBLOCK ZERO_ABI_BIT(0)

typedef struct syscall_process_wait_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t deadline_ns;
	uint64_t wait_token;
	syscall_process_exit_record_t exit_record;
} syscall_process_wait_descriptor_t;

#define SYSCALL_PROCESS_WAIT_DESCRIPTOR_V1_SIZE 112U

static_assert(sizeof(syscall_process_exit_record_t)
	== SYSCALL_PROCESS_EXIT_RECORD_V1_SIZE);
static_assert(alignof(syscall_process_exit_record_t) == 8);
static_assert(offsetof(syscall_process_exit_record_t, reason) == 6);
static_assert(offsetof(syscall_process_exit_record_t, status) == 16);
static_assert(offsetof(syscall_process_exit_record_t, process_identity) == 24);
static_assert(offsetof(syscall_process_exit_record_t, timestamp_ns) == 40);
static_assert(offsetof(syscall_process_exit_record_t, fault_address) == 48);
static_assert(offsetof(syscall_process_exit_record_t, audit_cookie) == 64);
static_assert(sizeof(syscall_process_wait_descriptor_t)
	== SYSCALL_PROCESS_WAIT_DESCRIPTOR_V1_SIZE);
static_assert(alignof(syscall_process_wait_descriptor_t) == 8);
static_assert(offsetof(syscall_process_wait_descriptor_t, deadline_ns) == 16);
static_assert(offsetof(syscall_process_wait_descriptor_t, wait_token) == 24);
static_assert(offsetof(syscall_process_wait_descriptor_t, exit_record) == 32);

#define SYSCALL_ENDPOINT_OP_WAIT ZERO_ABI_BIT(0)

#define SYSCALL_ENDPOINT_SHUTDOWN_SEND    ZERO_ABI_BIT(0)
#define SYSCALL_ENDPOINT_SHUTDOWN_RECEIVE ZERO_ABI_BIT(1)

enum syscall_endpoint_lifecycle {
	SYSCALL_ENDPOINT_LIFECYCLE_LIVE = 1,
	SYSCALL_ENDPOINT_LIFECYCLE_CLOSING = 2,
	SYSCALL_ENDPOINT_LIFECYCLE_DEAD = 3,
};

#define SYSCALL_ENDPOINT_STATE_SEND_CLOSED ZERO_ABI_BIT(0)
#define SYSCALL_ENDPOINT_STATE_RECEIVE_CLOSED ZERO_ABI_BIT(1)
#define SYSCALL_ENDPOINT_STATE_DRAIN_PENDING ZERO_ABI_BIT(2)
#define SYSCALL_ENDPOINT_STATE_DISCARD_COMPLETED ZERO_ABI_BIT(3)
#define SYSCALL_ENDPOINT_STATE_OWNER_DEATH_TRIGGERED ZERO_ABI_BIT(4)

enum syscall_endpoint_attachment_operation {
	SYSCALL_ENDPOINT_ATTACHMENT_COPY = 1,
	SYSCALL_ENDPOINT_ATTACHMENT_MOVE = 2,
};

typedef struct syscall_memory_slice_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t parent_memory;
	uint64_t offset;
	uint64_t length;
	uint32_t maximum_protections;
	uint32_t capability_flags;
	uint64_t rights;
} syscall_memory_slice_create_descriptor_t;

#define SYSCALL_MEMORY_SLICE_CREATE_DESCRIPTOR_V1_SIZE 56U

typedef struct syscall_endpoint_create_descriptor {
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
} syscall_endpoint_create_descriptor_t;

#define SYSCALL_ENDPOINT_CREATE_DESCRIPTOR_V1_SIZE 64U

typedef struct syscall_endpoint_create_descriptor_v2 {
	syscall_endpoint_create_descriptor_t v1;
	uint64_t resource_domain;
	uint64_t lifetime_owner_process;
} syscall_endpoint_create_descriptor_v2_t;

#define SYSCALL_ENDPOINT_CREATE_DESCRIPTOR_V2_SIZE 80U
static_assert(sizeof(syscall_endpoint_create_descriptor_v2_t) == 80);
static_assert(offsetof(syscall_endpoint_create_descriptor_v2_t,
	resource_domain) == 64);

typedef struct syscall_endpoint_send_descriptor {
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
} syscall_endpoint_send_descriptor_t;

#define SYSCALL_ENDPOINT_SEND_DESCRIPTOR_V1_SIZE 80U

typedef struct syscall_endpoint_attachment {
	uint64_t source;
	uint64_t rights;
	uint32_t capability_flags;
	uint16_t operation;
	uint16_t expected_object_type;
	uint64_t reserved;
} syscall_endpoint_attachment_t;

#define SYSCALL_ENDPOINT_ATTACHMENT_V1_SIZE 32U

typedef struct syscall_endpoint_receive_descriptor {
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
} syscall_endpoint_receive_descriptor_t;

#define SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE 88U

typedef struct syscall_endpoint_attachment_result {
	uint64_t handle;
	uint64_t rights;
	uint16_t object_type;
	uint16_t flags;
	uint32_t reserved;
} syscall_endpoint_attachment_result_t;

#define SYSCALL_ENDPOINT_ATTACHMENT_RESULT_V1_SIZE 24U

typedef struct syscall_endpoint_inspect_descriptor {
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
} syscall_endpoint_inspect_descriptor_t;

#define SYSCALL_ENDPOINT_INSPECT_DESCRIPTOR_V1_SIZE 64U

typedef struct syscall_wait_token_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved1;
} syscall_wait_token_create_descriptor_t;

#define SYSCALL_WAIT_TOKEN_CREATE_DESCRIPTOR_V1_SIZE 32U

static_assert(sizeof(syscall_memory_slice_create_descriptor_t) == 56);
static_assert(offsetof(syscall_memory_slice_create_descriptor_t, parent_memory) == 16);
static_assert(offsetof(syscall_memory_slice_create_descriptor_t, rights) == 48);
static_assert(sizeof(syscall_endpoint_create_descriptor_t) == 64);
static_assert(offsetof(syscall_endpoint_create_descriptor_t, queue_depth) == 16);
static_assert(offsetof(syscall_endpoint_create_descriptor_t, rights) == 48);
static_assert(sizeof(syscall_endpoint_send_descriptor_t) == 80);
static_assert(offsetof(syscall_endpoint_send_descriptor_t, deadline_ns) == 16);
static_assert(offsetof(syscall_endpoint_send_descriptor_t, attachments_offset) == 64);
static_assert(sizeof(syscall_endpoint_attachment_t) == 32);
static_assert(offsetof(syscall_endpoint_attachment_t, operation) == 20);
static_assert(sizeof(syscall_endpoint_receive_descriptor_t) == 88);
static_assert(offsetof(syscall_endpoint_receive_descriptor_t, inline_capacity) == 32);
static_assert(offsetof(syscall_endpoint_receive_descriptor_t, transaction_tag) == 48);
static_assert(offsetof(syscall_endpoint_receive_descriptor_t, required_size) == 80);
static_assert(sizeof(syscall_endpoint_attachment_result_t) == 24);
static_assert(offsetof(syscall_endpoint_attachment_result_t, object_type) == 16);
static_assert(sizeof(syscall_endpoint_inspect_descriptor_t) == 64);
static_assert(offsetof(syscall_endpoint_inspect_descriptor_t, lifecycle) == 16);
static_assert(offsetof(syscall_endpoint_inspect_descriptor_t, state_sequence) == 56);
static_assert(sizeof(syscall_wait_token_create_descriptor_t) == 32);
static_assert(offsetof(syscall_wait_token_create_descriptor_t, rights) == 16);
