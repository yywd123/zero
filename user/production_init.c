#include <service/registry_v1.h>

#define SYSCALL_DEBUG_WRITE 0
#define SYSCALL_PROCESS_EXIT 3
#define SYSCALL_CAP_CLOSE 4
#define SYSCALL_MEMORY_CREATE 7
#define SYSCALL_MEMORY_MAP 8
#define SYSCALL_THREAD_CREATE 11
#define SYSCALL_THREAD_START 12
#define SYSCALL_MEMORY_PROTECT 16
#define SYSCALL_MEMORY_SEAL 17
#define SYSCALL_MEMORY_MAP_PROCESS 20
#define SYSCALL_FUTEX_WAIT 33
#define SYSCALL_PROCESS_CREATE_V2 36
#define SYSCALL_PROCESS_WAIT 37

#define CAP_RIGHT_MEMORY_MAP (1ULL << 0)
#define CAP_RIGHT_MEMORY_PROTECT (1ULL << 1)
#define CAP_RIGHT_MEMORY_SEAL (1ULL << 2)
#define CAP_RIGHT_CLOSE (1ULL << 5)
#define CAP_RIGHT_PROCESS_CREATE_THREAD (1ULL << 16)
#define CAP_RIGHT_PROCESS_MAP_MEMORY (1ULL << 17)
#define CAP_RIGHT_PROCESS_INSTALL_CAPABILITY (1ULL << 21)
#define CAP_RIGHT_THREAD_START (1ULL << 24)
#define CAP_RIGHT_PROCESS_WAIT (1ULL << 38)

#define MEMORY_PROT_READ (1U << 0)
#define MEMORY_PROT_WRITE (1U << 1)
#define MEMORY_PROT_EXEC (1U << 2)
#define MEMORY_SEAL_EXEC_FINAL (1U << 1)

#define CHILD_CODE_SOURCE 0x0000000000600000ULL
#define CHILD_CODE_VADDR 0x0000000000400000ULL
#define CHILD_STACK_BASE 0x00007fffffdfc000ULL

#define BOOTSTRAP_MAGIC 0x5a425354U
#define BOOTSTRAP_VERSION 1U
#define BOOTSTRAP_SIZE 128U
#define BOOTSTRAP_PAGE_SIZE 4096ULL
#define BOOTSTRAP_USER_MIN 0x10000ULL
#define BOOTSTRAP_USER_MAX 0x00007fffffe00000ULL
#define BOOTSTRAP_AUDIT_COOKIE 0x5048494e49543031ULL
#define OWNER_COOKIE 0x4f574e45525f5631ULL

typedef struct production_bootstrap_block {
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
} production_bootstrap_block_t;

typedef struct owner_context {
	uint64_t cookie;
	uint32_t assertions;
	bool failed;
} owner_context_t;

typedef struct process_create_descriptor {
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
} process_create_descriptor_t;

typedef struct thread_create_descriptor {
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
} thread_create_descriptor_t;

typedef struct process_exit_record {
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
} process_exit_record_t;

typedef struct process_wait_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t deadline_ns;
	uint64_t wait_token;
	process_exit_record_t exit_record;
} process_wait_descriptor_t;

extern const uint8_t production_debug_child_start[];
extern const uint8_t production_debug_child_end[];

static_assert(sizeof(production_bootstrap_block_t) == BOOTSTRAP_SIZE);
static_assert(offsetof(production_bootstrap_block_t, process_self) == 16);
static_assert(offsetof(production_bootstrap_block_t, reserved_authority0) == 40);
static_assert(sizeof(process_create_descriptor_t) == 64);
static_assert(sizeof(thread_create_descriptor_t) == 96);
static_assert(sizeof(process_exit_record_t) == 80);
static_assert(sizeof(process_wait_descriptor_t) == 112);

void *memset(void *destination, int value, size_t size) {
	uint8_t *bytes = destination;
	for(size_t i = 0; i < size; i++) bytes[i] = (uint8_t)value;
	return destination;
}

void *memcpy(void *destination, const void *source, size_t size) {
	uint8_t *out = destination;
	const uint8_t *in = source;
	for(size_t i = 0; i < size; i++) out[i] = in[i];
	return destination;
}

static int64_t syscall6(uint64_t number, uint64_t argument0,
		uint64_t argument1, uint64_t argument2, uint64_t argument3,
		uint64_t argument4, uint64_t argument5) {
	register uint64_t r10 asm("r10") = argument3;
	register uint64_t r8 asm("r8") = argument4;
	register uint64_t r9 asm("r9") = argument5;
	register uint64_t rax asm("rax") = number;
	register uint64_t rdi asm("rdi") = argument0;
	register uint64_t rsi asm("rsi") = argument1;
	register uint64_t rdx asm("rdx") = argument2;
	asm volatile("int $0x80" : "+a"(rax)
		: "D"(rdi), "S"(rsi), "d"(rdx), "r"(r10), "r"(r8), "r"(r9)
		: "rcx", "r11", "memory");
	return (int64_t)rax;
}

__attribute__((noreturn)) static void process_exit(uint64_t status) {
	(void)syscall6(SYSCALL_PROCESS_EXIT, status, 0, 0, 0, 0, 0);
	__builtin_trap();
}

static bool bootstrap_valid(const production_bootstrap_block_t *block,
		size_t size) {
	if(!block || ((uintptr_t)block & 7) || size != BOOTSTRAP_SIZE)
		return false;
	if(block->magic != BOOTSTRAP_MAGIC || block->version != BOOTSTRAP_VERSION
			|| block->flags != 0 || block->size != BOOTSTRAP_SIZE
			|| block->reserved0 != 0 || block->process_self == 0
			|| block->thread_self == 0 || block->root_resource_domain == 0
			|| block->reserved_authority0 != 0
			|| block->page_size != BOOTSTRAP_PAGE_SIZE
			|| block->user_vaddr_min != BOOTSTRAP_USER_MIN
			|| block->user_vaddr_max != BOOTSTRAP_USER_MAX
			|| block->audit_cookie != BOOTSTRAP_AUDIT_COOKIE)
		return false;
	for(size_t i = 0; i < 4; i++) if(block->reserved1[i] != 0) return false;
	return true;
}

static void assert_owner(void *opaque) {
	owner_context_t *owner = opaque;
	if(!owner || owner->cookie != OWNER_COOKIE || owner->assertions != 0) {
		if(owner) owner->failed = true;
		return;
	}
	owner->assertions++;
}

static bool debug_write_child_denied(uint64_t root_resource_domain) {
	process_create_descriptor_t process_descriptor = {
		.size = sizeof(process_descriptor),
		.version = 1,
		.resource_domain = root_resource_domain,
		.rights = CAP_RIGHT_PROCESS_CREATE_THREAD
			| CAP_RIGHT_PROCESS_MAP_MEMORY
			| CAP_RIGHT_PROCESS_INSTALL_CAPABILITY | CAP_RIGHT_PROCESS_WAIT
			| CAP_RIGHT_CLOSE,
		.abi_identity = 1,
	};
	int64_t child = syscall6(SYSCALL_PROCESS_CREATE_V2,
		(uintptr_t)&process_descriptor, 0, 0, 0, 0, 0);
	if(child < 0) return false;

	const size_t child_size = (size_t)(production_debug_child_end
		- production_debug_child_start);
	int64_t code = syscall6(SYSCALL_MEMORY_CREATE, BOOTSTRAP_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL
			| CAP_RIGHT_CLOSE, 0, 0, 0, 0);
	if(code < 0 || child_size == 0 || child_size > BOOTSTRAP_PAGE_SIZE)
		return false;
	if(syscall6(SYSCALL_MEMORY_MAP, code, CHILD_CODE_SOURCE,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0, 0) != 0)
		return false;
	memcpy((void *)CHILD_CODE_SOURCE, production_debug_child_start, child_size);
	if(syscall6(SYSCALL_MEMORY_PROTECT, code, MEMORY_PROT_READ, 0, 0, 0, 0)
			!= 0
			|| syscall6(SYSCALL_MEMORY_SEAL, code, 0, BOOTSTRAP_PAGE_SIZE,
				MEMORY_SEAL_EXEC_FINAL, 0, 0) != 0
			|| syscall6(SYSCALL_MEMORY_MAP_PROCESS, code, child,
				CHILD_CODE_VADDR, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0, 0) != 0)
		return false;

	int64_t stack = syscall6(SYSCALL_MEMORY_CREATE, BOOTSTRAP_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0, 0);
	if(stack < 0 || syscall6(SYSCALL_MEMORY_MAP_PROCESS, stack, child,
			CHILD_STACK_BASE, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0)
		return false;

	thread_create_descriptor_t thread_descriptor = {
		.size = sizeof(thread_descriptor),
		.version = 2,
		.process = (uint64_t)child,
		.instruction_pointer = CHILD_CODE_VADDR,
		.stack_pointer = CHILD_STACK_BASE + BOOTSTRAP_PAGE_SIZE - 16,
		.stack_base = CHILD_STACK_BASE,
		.stack_size = BOOTSTRAP_PAGE_SIZE,
		.rights = CAP_RIGHT_THREAD_START | CAP_RIGHT_CLOSE,
	};
	int64_t thread = syscall6(SYSCALL_THREAD_CREATE,
		(uintptr_t)&thread_descriptor, 0, 0, 0, 0, 0);
	if(thread < 0 || syscall6(SYSCALL_THREAD_START, thread, 0, 0, 0, 0, 0)
			!= 0)
		return false;

	process_wait_descriptor_t wait_descriptor = {
		.size = sizeof(wait_descriptor),
		.version = 1,
		.deadline_ns = UINT64_MAX,
	};
	if(syscall6(SYSCALL_PROCESS_WAIT, child, (uintptr_t)&wait_descriptor,
			0, 0, 0, 0) != 0
			|| wait_descriptor.exit_record.reason != 1
			|| wait_descriptor.exit_record.status != 0)
		return false;
	(void)syscall6(SYSCALL_CAP_CLOSE, thread, 0, 0, 0, 0, 0);
	(void)syscall6(SYSCALL_CAP_CLOSE, stack, 0, 0, 0, 0, 0);
	(void)syscall6(SYSCALL_CAP_CLOSE, code, 0, 0, 0, 0, 0);
	(void)syscall6(SYSCALL_CAP_CLOSE, child, 0, 0, 0, 0, 0);
	return true;
}

__attribute__((noreturn)) void init_main(
		const production_bootstrap_block_t *block, size_t size) {
	if(!bootstrap_valid(block, size)) process_exit(1);

	registry_v1_t registry;
	supervisor_v1_t supervisor;
	owner_context_t owner = { .cookie = OWNER_COOKIE };
	registry_v1_init(&registry, block->boot_generation);
	registry_v1_set_owner_assert(&registry, assert_owner, &owner);
	supervisor_v1_init(&supervisor, 2, 1000000, 4000000);

	if(registry.epoch != (block->boot_generation ? block->boot_generation : 1)
			|| registry_v1_enroll(&registry, block->process_self,
				block->root_resource_domain, block->thread_self, 0, true)
				!= REGISTRY_V1_OK
			|| owner.failed || owner.assertions != 1
			|| !registry.enrollments[0].occupied
			|| registry.enrollments[0].identity != block->process_self)
		process_exit(2);

	uint64_t restart_at = 0;
	if(!supervisor_v1_record_failure(&supervisor, block->boot_timestamp_ns,
			&restart_at) || restart_at < block->boot_timestamp_ns
			|| supervisor.attempts != 1)
		process_exit(3);
	supervisor_v1_record_stable(&supervisor);
	if(supervisor.attempts != 0 || supervisor.exhausted) process_exit(4);
	if(!debug_write_child_denied(block->root_resource_domain)) process_exit(5);

	static const char ready[] = "zero: production init ready\n";
	if(syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)ready, sizeof(ready) - 1,
			0, 0, 0, 0) != (int64_t)(sizeof(ready) - 1))
		process_exit(6);

	uint32_t futex = 0;
	for(;;) {
		int64_t result = syscall6(SYSCALL_FUTEX_WAIT, (uintptr_t)&futex, 0, 0,
			UINT64_MAX, 0, 0);
		if(result != 0) process_exit(7);
	}
}
