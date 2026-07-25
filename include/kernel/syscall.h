#pragma once

#include <kernel/intr.h>
#include <kernel/capability.h>
#include <kernel/sched.h>

#define SYSCALL_VECTOR INTERRUPT_VECTOR_SYSCALL

/*
 * Phase 2 user ABI version.  The version belongs in public descriptors, not
 * in the syscall number: syscall numbers remain a single stable namespace.
 */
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
};

/* Stable user-visible state encodings; never expose internal enum ordinals. */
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

/* Phase 2 freezes the Linux-compatible numeric errno subset used by syscalls. */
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

static_assert(EPERM == SYSCALL_EPERM && ENOENT == SYSCALL_ENOENT
	&& ESRCH == SYSCALL_ESRCH && EIO == SYSCALL_EIO
	&& E2BIG == SYSCALL_E2BIG && EBADF == SYSCALL_EBADF
	&& EAGAIN == SYSCALL_EAGAIN
	&& ENOMEM == SYSCALL_ENOMEM && EFAULT == SYSCALL_EFAULT
	&& EBUSY == SYSCALL_EBUSY && EEXIST == SYSCALL_EEXIST
	&& EINVAL == SYSCALL_EINVAL && ENOSPC == SYSCALL_ENOSPC
	&& EPIPE == SYSCALL_EPIPE && ERANGE == SYSCALL_ERANGE
	&& EDEADLK == SYSCALL_EDEADLK && ENOSYS == SYSCALL_ENOSYS
	&& ELOOP == SYSCALL_ELOOP && ENOTSUP == SYSCALL_ENOTSUP
	&& EMSGSIZE == SYSCALL_EMSGSIZE
	&& EPROTONOSUPPORT == SYSCALL_EPROTONOSUPPORT
	&& EOVERFLOW == SYSCALL_EOVERFLOW && EALREADY == SYSCALL_EALREADY
	&& ESTALE == SYSCALL_ESTALE && EDQUOT == SYSCALL_EDQUOT
	&& ECANCELED == SYSCALL_ECANCELED
	&& EKEYREVOKED == SYSCALL_EKEYREVOKED
	&& ETIMEDOUT == SYSCALL_ETIMEDOUT);

/*
 * V1 is a fixed-width wire layout.  `size` may be larger than the V1 size so
 * a future compatible tail can be ignored by a V1 kernel.  Unknown versions,
 * flags and non-zero reserved fields are rejected.
 */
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
} syscall_thread_create_descriptor_t;

#define SYSCALL_THREAD_CREATE_DESCRIPTOR_V1_SIZE 72U

static_assert(sizeof(syscall_thread_create_descriptor_t)
	== SYSCALL_THREAD_CREATE_DESCRIPTOR_V1_SIZE);
static_assert(offsetof(syscall_thread_create_descriptor_t, process) == 16);
static_assert(offsetof(syscall_thread_create_descriptor_t, rights) == 56);

#define SYSCALL_ENDPOINT_OP_WAIT BIT(0)

#define SYSCALL_ENDPOINT_SHUTDOWN_SEND    BIT(0)
#define SYSCALL_ENDPOINT_SHUTDOWN_RECEIVE BIT(1)

enum syscall_endpoint_lifecycle {
	SYSCALL_ENDPOINT_LIFECYCLE_LIVE = 1,
	SYSCALL_ENDPOINT_LIFECYCLE_CLOSING = 2,
	SYSCALL_ENDPOINT_LIFECYCLE_DEAD = 3,
};

#define SYSCALL_ENDPOINT_STATE_SEND_CLOSED BIT(0)
#define SYSCALL_ENDPOINT_STATE_RECEIVE_CLOSED BIT(1)
#define SYSCALL_ENDPOINT_STATE_DRAIN_PENDING BIT(2)
#define SYSCALL_ENDPOINT_STATE_DISCARD_COMPLETED BIT(3)
#define SYSCALL_ENDPOINT_STATE_OWNER_DEATH_TRIGGERED BIT(4)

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

void syscall_init(void);
