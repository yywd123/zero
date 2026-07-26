#include <zero/abi.h>
#include <service/registry_v1.h>

#define CHILD_CODE_SOURCE 0x0000000000600000ULL
#define CHILD_CODE_VADDR 0x0000000000400000ULL
#define CHILD_STACK_BASE 0x00007fffffdfc000ULL
#define REGISTRY_ARENA_VADDR 0x0000000000700000ULL
#define REGISTRY_ARENA_PAGES 18ULL

#define BOOTSTRAP_AUDIT_COOKIE 0x5048494e49543031ULL
#define OWNER_COOKIE 0x4f574e45525f5631ULL

typedef struct owner_context {
	uint64_t cookie;
	uint32_t assertions;
	bool failed;
} owner_context_t;

extern const uint8_t production_debug_child_start[];
extern const uint8_t production_debug_child_end[];

static_assert(sizeof(registry_v1_t)
	<= REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE);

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

static bool bootstrap_valid(const zero_production_bootstrap_v1_t *block,
		size_t size) {
	if(!block || ((uintptr_t)block & 7)
			|| size != ZERO_PRODUCTION_BOOTSTRAP_V1_SIZE)
		return false;
	if(block->magic != ZERO_PRODUCTION_BOOTSTRAP_V1_MAGIC
			|| block->version != ZERO_PRODUCTION_BOOTSTRAP_V1_VERSION
			|| block->flags != 0
			|| block->size != ZERO_PRODUCTION_BOOTSTRAP_V1_SIZE
			|| block->reserved0 != 0 || block->process_self == 0
			|| block->thread_self == 0 || block->root_resource_domain == 0
			|| block->reserved_authority0 != 0
			|| block->page_size != ZERO_PAGE_SIZE
			|| block->user_vaddr_min != ZERO_USER_VADDR_MIN
			|| block->user_vaddr_max != ZERO_USER_VADDR_MAX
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
	syscall_process_create_v2_descriptor_t process_descriptor = {
		.size = sizeof(process_descriptor),
		.version = SYSCALL_ABI_VERSION,
		.resource_domain = root_resource_domain,
		.rights = CAP_RIGHT_PROCESS_CREATE_THREAD
			| CAP_RIGHT_PROCESS_MAP_MEMORY
			| CAP_RIGHT_PROCESS_INSTALL_CAPABILITY | CAP_RIGHT_PROCESS_WAIT
			| CAP_RIGHT_CLOSE,
		.abi_identity = SYSCALL_ABI_IDENTITY_ZERO_NATIVE,
	};
	int64_t child = syscall6(SYSCALL_PROCESS_CREATE_V2,
		(uintptr_t)&process_descriptor, 0, 0, 0, 0, 0);
	if(child < 0) return false;

	const size_t child_size = (size_t)(production_debug_child_end
		- production_debug_child_start);
	int64_t code = syscall6(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL
			| CAP_RIGHT_CLOSE, 0, 0, 0, 0);
	if(code < 0 || child_size == 0 || child_size > ZERO_PAGE_SIZE)
		return false;
	if(syscall6(SYSCALL_MEMORY_MAP, code, CHILD_CODE_SOURCE,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0, 0) != 0)
		return false;
	memcpy((void *)CHILD_CODE_SOURCE, production_debug_child_start, child_size);
	if(syscall6(SYSCALL_MEMORY_PROTECT, code, MEMORY_PROT_READ, 0, 0, 0, 0)
			!= 0
			|| syscall6(SYSCALL_MEMORY_SEAL, code, 0, ZERO_PAGE_SIZE,
				MEMORY_SEAL_EXEC_FINAL, 0, 0) != 0
			|| syscall6(SYSCALL_MEMORY_MAP_PROCESS, code, child,
				CHILD_CODE_VADDR, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0, 0) != 0)
		return false;

	int64_t stack = syscall6(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0, 0);
	if(stack < 0 || syscall6(SYSCALL_MEMORY_MAP_PROCESS, stack, child,
			CHILD_STACK_BASE, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0)
		return false;

	syscall_thread_create_descriptor_t thread_descriptor = {
		.size = sizeof(thread_descriptor),
		.version = SYSCALL_THREAD_CREATE_DESCRIPTOR_VERSION_V2,
		.process = (uint64_t)child,
		.instruction_pointer = CHILD_CODE_VADDR,
		.stack_pointer = CHILD_STACK_BASE + ZERO_PAGE_SIZE - 16,
		.stack_base = CHILD_STACK_BASE,
		.stack_size = ZERO_PAGE_SIZE,
		.rights = CAP_RIGHT_THREAD_START | CAP_RIGHT_CLOSE,
	};
	int64_t thread = syscall6(SYSCALL_THREAD_CREATE,
		(uintptr_t)&thread_descriptor, 0, 0, 0, 0, 0);
	if(thread < 0 || syscall6(SYSCALL_THREAD_START, thread, 0, 0, 0, 0, 0)
			!= 0)
		return false;

	syscall_process_wait_descriptor_t wait_descriptor = {
		.size = sizeof(wait_descriptor),
		.version = SYSCALL_ABI_VERSION,
		.deadline_ns = UINT64_MAX,
	};
	if(syscall6(SYSCALL_PROCESS_WAIT, child, (uintptr_t)&wait_descriptor,
			0, 0, 0, 0) != 0
			|| wait_descriptor.exit_record.reason
				!= SYSCALL_PROCESS_EXIT_REASON_NORMAL
			|| wait_descriptor.exit_record.status != 0)
		return false;
	(void)syscall6(SYSCALL_CAP_CLOSE, thread, 0, 0, 0, 0, 0);
	(void)syscall6(SYSCALL_CAP_CLOSE, stack, 0, 0, 0, 0, 0);
	(void)syscall6(SYSCALL_CAP_CLOSE, code, 0, 0, 0, 0, 0);
	(void)syscall6(SYSCALL_CAP_CLOSE, child, 0, 0, 0, 0, 0);
	return true;
}

__attribute__((noreturn)) void init_main(
		const zero_production_bootstrap_v1_t *block, size_t size) {
	if(!bootstrap_valid(block, size)) process_exit(1);

	const uint64_t arena_size = REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE;
	if(arena_size == 0 || (arena_size & (ZERO_PAGE_SIZE - 1)) != 0
			|| (REGISTRY_ARENA_VADDR & (ZERO_PAGE_SIZE - 1)) != 0
			|| REGISTRY_ARENA_VADDR < ZERO_USER_VADDR_MIN
			|| REGISTRY_ARENA_VADDR >= ZERO_USER_VADDR_MAX
			|| arena_size > ZERO_USER_VADDR_MAX - REGISTRY_ARENA_VADDR)
		process_exit(2);
	int64_t registry_handle = syscall6(SYSCALL_MEMORY_CREATE,
		arena_size,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0, 0);
	if(registry_handle < 0) process_exit(2);
	if(syscall6(SYSCALL_MEMORY_MAP, registry_handle, REGISTRY_ARENA_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0, 0) != 0) {
		(void)syscall6(SYSCALL_CAP_CLOSE, registry_handle, 0, 0, 0, 0, 0);
		process_exit(2);
	}
	if(syscall6(SYSCALL_CAP_CLOSE, registry_handle, 0, 0, 0, 0, 0) != 0)
		process_exit(2);
	registry_v1_t *registry = (registry_v1_t *)REGISTRY_ARENA_VADDR;
	supervisor_v1_t supervisor;
	owner_context_t owner = { .cookie = OWNER_COOKIE };
	registry_v1_init(registry, block->boot_generation);
	registry_v1_set_owner_assert(registry, assert_owner, &owner);
	supervisor_v1_init(&supervisor, 2, 1000000, 4000000);

	if(registry->epoch != (block->boot_generation ? block->boot_generation : 1)
			|| registry_v1_enroll(registry, block->process_self,
				block->root_resource_domain, block->thread_self, 0, true)
				!= REGISTRY_V1_OK
			|| owner.failed || owner.assertions != 1
			|| !registry->enrollments[0].occupied
			|| registry->enrollments[0].identity != block->process_self)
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
