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
	SYSCALL_EALREADY = 114,
	SYSCALL_ESTALE = 116,
	SYSCALL_EDQUOT = 122,
	SYSCALL_EKEYREVOKED = 128,
	SYSCALL_ETIMEDOUT = 110,
};

static_assert(EPERM == SYSCALL_EPERM && ENOENT == SYSCALL_ENOENT
	&& ESRCH == SYSCALL_ESRCH && EIO == SYSCALL_EIO
	&& E2BIG == SYSCALL_E2BIG && EBADF == SYSCALL_EBADF
	&& ENOMEM == SYSCALL_ENOMEM && EFAULT == SYSCALL_EFAULT
	&& EBUSY == SYSCALL_EBUSY && EEXIST == SYSCALL_EEXIST
	&& EINVAL == SYSCALL_EINVAL && ENOSPC == SYSCALL_ENOSPC
	&& EPIPE == SYSCALL_EPIPE && ERANGE == SYSCALL_ERANGE
	&& EDEADLK == SYSCALL_EDEADLK && ENOSYS == SYSCALL_ENOSYS
	&& ELOOP == SYSCALL_ELOOP && ENOTSUP == SYSCALL_ENOTSUP
	&& EPROTONOSUPPORT == SYSCALL_EPROTONOSUPPORT
	&& EOVERFLOW == SYSCALL_EOVERFLOW && EALREADY == SYSCALL_EALREADY
	&& ESTALE == SYSCALL_ESTALE && EDQUOT == SYSCALL_EDQUOT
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

void syscall_init(void);
