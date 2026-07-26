#include <kernel/production_init.h>

#include <zero/abi.h>
#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/process.h>
#include <kernel/resource_domain.h>
#include <kernel/sched.h>

#include <mm/memory_object.h>
#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/memutils.h>

#define PRODUCTION_INIT_CODE_VADDR 0x0000000000400000ULL
#define PRODUCTION_INIT_BOOTSTRAP_VADDR 0x0000000000500000ULL
#define PRODUCTION_INIT_STACK_PAGES 32U
#define PRODUCTION_INIT_STACK_BASE \
	(USER_VADDR_MAX - PRODUCTION_INIT_STACK_PAGES * MEM_4K)
#define PRODUCTION_INIT_AUDIT_COOKIE 0x5048494e49543031ULL

extern const uint8_t __production_init_start[];
extern const uint8_t __production_init_end[];

static void production_init_fail(const char *stage, int error) {
	panic("production init: stage=%s errno=%d", stage, error);
}

static void production_init_copy(memory_object_t *object,
	const uint8_t *source, size_t size) {
	for(size_t offset = 0; offset < size; offset += MEM_4K) {
		size_t chunk = size - offset;
		if(chunk > MEM_4K) chunk = MEM_4K;
		memcpy((void *)vmem_higher_half_from_page(
			object->pages[offset >> MEM_4KSHIFT]), source + offset, chunk);
	}
}

void production_init_bootstrap(void) {
	const size_t image_size = (size_t)(__production_init_end
		- __production_init_start);
	if(image_size == 0 || image_size > 128 * MEM_1K)
		production_init_fail("artifact", -E2BIG);
	size_t code_size = (image_size + MEM_4KMASK) & ~MEM_4KMASK;

	resource_domain_t *root_domain = NULL;
	int ret = resource_domain_create_root(&root_domain);
	if(ret != 0) production_init_fail("root-domain", ret);

	process_t *process = NULL;
	ret = process_create_production_bootstrap(root_domain,
		PRODUCTION_INIT_AUDIT_COOKIE, &process);
	if(ret != 0) production_init_fail("process-create", ret);

	memory_object_t *code = NULL;
	memory_object_t *stack = NULL;
	memory_object_t *bootstrap = NULL;
	if((ret = memory_object_create(code_size, &code)) != 0
			|| (ret = memory_object_commit(code)) != 0)
		production_init_fail("code-create", ret);
	production_init_copy(code, __production_init_start, image_size);
	if((ret = memory_object_seal_executable(code)) != 0
			|| (ret = memory_object_map_fixed(&process->address_space, code,
				PRODUCTION_INIT_CODE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_EXEC)) != 0)
		production_init_fail("code-rx", ret);

	if((ret = memory_object_create(PRODUCTION_INIT_STACK_PAGES * MEM_4K,
			&stack)) != 0 || (ret = memory_object_commit(stack)) != 0
			|| (ret = memory_object_map_fixed(&process->address_space, stack,
				PRODUCTION_INIT_STACK_BASE,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE)) != 0)
		production_init_fail("stack-rw-nx", ret);

	if((ret = memory_object_create(MEM_4K, &bootstrap)) != 0
			|| (ret = memory_object_commit(bootstrap)) != 0
			|| (ret = memory_object_map_fixed(&process->address_space, bootstrap,
				PRODUCTION_INIT_BOOTSTRAP_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE)) != 0)
		production_init_fail("bootstrap-rw", ret);

	thread_start_context_t context = {
		.instruction_pointer = PRODUCTION_INIT_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - 16,
		.stack_base = PRODUCTION_INIT_STACK_BASE,
		.stack_size = PRODUCTION_INIT_STACK_PAGES * MEM_4K,
		.initial_argument0 = PRODUCTION_INIT_BOOTSTRAP_VADDR,
		.initial_argument1 = ZERO_PRODUCTION_BOOTSTRAP_V1_SIZE,
		.fs_base = 0,
	};
	thread_t *thread = NULL;
	if((ret = thread_create(process, &context, &thread)) != 0)
		production_init_fail("thread-create-v2", ret);

	cap_handle_t process_self = CAP_HANDLE_INVALID;
	cap_handle_t thread_self = CAP_HANDLE_INVALID;
	cap_handle_t root_handle = CAP_HANDLE_INVALID;
	uint64_t process_rights = CAP_RIGHT_PROCESS_CREATE_THREAD
		| CAP_RIGHT_PROCESS_MAP_MEMORY | CAP_RIGHT_PROCESS_INSTALL_CAPABILITY
		| CAP_RIGHT_PROCESS_INSPECT | CAP_RIGHT_PROCESS_WAIT
		| CAP_RIGHT_PROCESS_TERMINATE | CAP_RIGHT_PROCESS_BIND_LIFETIME
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE
		| CAP_RIGHT_REVOKE;
	uint64_t thread_rights = CAP_RIGHT_THREAD_START | CAP_RIGHT_THREAD_INSPECT
		| CAP_RIGHT_THREAD_TERMINATE | CAP_RIGHT_DUPLICATE
		| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE;
	if((ret = capability_install(&process->capabilities, &process->object,
			process_rights, CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
			&process_self)) != 0
			|| (ret = capability_install(&process->capabilities, &thread->object,
				thread_rights, CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
				&thread_self)) != 0
			|| (ret = capability_install(&process->capabilities,
				&root_domain->object, CAP_RIGHT_RESOURCE_DOMAIN_ALL,
				CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, &root_handle)) != 0)
		production_init_fail("capability-install", ret);

	zero_production_bootstrap_v1_t block = {
		.magic = ZERO_PRODUCTION_BOOTSTRAP_V1_MAGIC,
		.version = ZERO_PRODUCTION_BOOTSTRAP_V1_VERSION,
		.size = ZERO_PRODUCTION_BOOTSTRAP_V1_SIZE,
		.process_self = process_self,
		.thread_self = thread_self,
		.root_resource_domain = root_handle,
		.boot_timestamp_ns = clocksource_ns(),
		.boot_generation = 1,
		.page_size = MEM_4K,
		.user_vaddr_min = USER_VADDR_MIN,
		.user_vaddr_max = USER_VADDR_MAX,
		.audit_cookie = PRODUCTION_INIT_AUDIT_COOKIE,
	};
	memcpy((void *)vmem_higher_half_from_page(bootstrap->pages[0]), &block,
		sizeof(block));
	if((ret = memory_object_protect_in(bootstrap, &process->address_space,
			MEMORY_PROT_READ)) != 0
			|| (ret = memory_object_seal_range(bootstrap, 0, MEM_4K,
				MEMORY_SEAL_NO_WRITE)) != 0)
		production_init_fail("bootstrap-ro-nx", ret);

	if((ret = thread_start(thread)) != 0)
		production_init_fail("thread-start", ret);

	kobject_put(&code->object);
	kobject_put(&stack->object);
	kobject_put(&bootstrap->object);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	kobject_put(&root_domain->object);
}
