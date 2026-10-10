#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>
#include <zero/experimental/memory_object.h>

#define ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE \
	UINT64_C(0x7f000200)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE \
	UINT64_C(0x7f000201)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT \
	UINT64_C(0x7f000202)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE \
	UINT64_C(0x7f000203)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START \
	UINT64_C(0x7f000204)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND \
	UINT64_C(0x7f000205)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME \
	UINT64_C(0x7f000206)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE \
	UINT64_C(0x7f000207)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT \
	UINT64_C(0x7f000208)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_RESOURCE_DOMAIN_CREATE \
	UINT64_C(0x7f000209)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS \
	UINT64_C(0x7f00020a)

/* Rights are object-local; bit positions are intentionally reusable. */
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD \
	(UINT64_C(1) << 16)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY \
	(UINT64_C(1) << 17)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE \
	(UINT64_C(1) << 19)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT \
	(UINT64_C(1) << 20)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY \
	(UINT64_C(1) << 21)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT \
	(UINT64_C(1) << 38)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME \
	(UINT64_C(1) << 42)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START (UINT64_C(1) << 24)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND (UINT64_C(1) << 25)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE \
	(UINT64_C(1) << 26)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT (UINT64_C(1) << 27)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_CHILD \
	(UINT64_C(1) << 39)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS \
	(UINT64_C(1) << 40)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_ENDPOINT \
	(UINT64_C(1) << 41)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_WAITSET \
	(UINT64_C(1) << 18)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_CHILD \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_ENDPOINT \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_WAITSET \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC 0x5a424e44U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE 144U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE UINT64_C(1)

enum zero_experimental_construction_process_state {
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT = 1,
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_ACTIVE = 2,
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_TERMINATING = 3,
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_EXITED = 4,
};

enum zero_experimental_construction_thread_state {
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_INERT = 1,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNABLE = 2,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNING = 3,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_BLOCKED = 4,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED = 5,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_EXITED = 6,
};

typedef struct zero_experimental_construction_process_create_descriptor {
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
} zero_experimental_construction_process_create_descriptor_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_CREATE_DESCRIPTOR_SIZE 64U

typedef struct zero_experimental_construction_process_inspect_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint32_t state;
	uint32_t reserved1;
	uint64_t process_identity;
	uint64_t audit_cookie;
	uint64_t reserved2[3];
} zero_experimental_construction_process_inspect_descriptor_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_INSPECT_DESCRIPTOR_SIZE 64U

typedef struct zero_experimental_construction_thread_create_request {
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
} zero_experimental_construction_thread_create_request_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_CREATE_REQUEST_SIZE 96U

typedef struct zero_experimental_construction_resource_domain_create_descriptor {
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
} zero_experimental_construction_resource_domain_create_descriptor_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_CREATE_DESCRIPTOR_SIZE \
	136U

typedef struct zero_experimental_construction_production_bootstrap {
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
	uint64_t bundle_address;
	uint64_t bundle_bytes;
	uint64_t reserved1[4];
} zero_experimental_construction_production_bootstrap_t;

static_assert(sizeof(zero_experimental_construction_process_create_descriptor_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_construction_process_create_descriptor_t,
	resource_domain) == 16);
static_assert(offsetof(zero_experimental_construction_process_create_descriptor_t,
	abi_identity) == 48);
static_assert(sizeof(zero_experimental_construction_process_inspect_descriptor_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_INSPECT_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_construction_process_inspect_descriptor_t,
	state) == 16);
static_assert(offsetof(zero_experimental_construction_process_inspect_descriptor_t,
	process_identity) == 24);
static_assert(sizeof(zero_experimental_construction_thread_create_request_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_CREATE_REQUEST_SIZE);
static_assert(alignof(zero_experimental_construction_thread_create_request_t)
	== 8);
static_assert(offsetof(zero_experimental_construction_thread_create_request_t,
	process) == 16);
static_assert(offsetof(zero_experimental_construction_thread_create_request_t,
	rights) == 56);
static_assert(offsetof(zero_experimental_construction_thread_create_request_t,
	fs_base) == 88);
static_assert(sizeof(
	zero_experimental_construction_resource_domain_create_descriptor_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(
	zero_experimental_construction_resource_domain_create_descriptor_t,
	parent_domain) == 16);
static_assert(offsetof(
	zero_experimental_construction_resource_domain_create_descriptor_t,
	rights) == 104);
static_assert(sizeof(zero_experimental_construction_production_bootstrap_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE);
static_assert(offsetof(zero_experimental_construction_production_bootstrap_t,
	process_self) == 16);
static_assert(offsetof(zero_experimental_construction_production_bootstrap_t,
	root_resource_domain) == 32);
static_assert(offsetof(zero_experimental_construction_production_bootstrap_t,
	audit_cookie) == 88);
static_assert(offsetof(zero_experimental_construction_production_bootstrap_t,
	bundle_address) == 96);
static_assert(offsetof(zero_experimental_construction_production_bootstrap_t,
	bundle_bytes) == 104);
