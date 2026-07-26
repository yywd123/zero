#include <zero/registry_actor_v1.h>
#include <zero/runtime.h>
#include <zero/supervisor_backend_v1.h>
#include <service/native_image_v1.h>
#include <service/spawn_v1.h>
#include <service/supervisor_runtime_v1.h>

#define CHILD_CODE_VADDR 0x0000000000400000ULL
#define CHILD_BOOTSTRAP_VADDR 0x0000000000500000ULL
#define CHILD_DESCRIPTOR_VADDR 0x0000000000600000ULL
#define CHILD_LOADER_STAGING_VADDR 0x0000000000610000ULL
#define CHILD_STACK_BASE 0x00007fffffdfc000ULL
#define REGISTRY_ARENA_VADDR 0x0000000000700000ULL
#define REGISTRY_ARENA_PAGES 32ULL
#define ACTOR_DESCRIPTOR_BUILD 0x0000000000880000ULL
#define ACTOR_DESCRIPTOR_SCRATCH_BASE 0x0000000000890000ULL

#define BOOTSTRAP_AUDIT_COOKIE 0x5048494e49543031ULL
#define PROVIDER_AUDIT_COOKIE 0x50524f5649444552ULL
#define CLIENT_AUDIT_COOKIE 0x434c49454e543031ULL
#define PROVIDER_SERVICE_COOKIE 0x50524f565f5631ULL
#define PROVIDER_ENROLLMENT_SEED 0x1000ULL
#define PROVIDER_NONCE_SEED 0x7000ULL
#define PRODUCTION_POLL_LIMIT 100000U
#define PRODUCTION_IDLE_YIELDS 8U

typedef struct production_child {
	spawn_v1_result_t spawn;
	uint64_t request_receive;
	uint64_t reply_send;
	uint64_t descriptor_slice;
	uint64_t descriptor_memory;
	uint64_t descriptor_token;
	uint64_t enrollment_identity;
	uintptr_t descriptor_scratch_address;
	uint16_t role;
} production_child_t;

typedef struct production_state {
	zero_registry_actor_v1_t actor;
	supervisor_runtime_v1_t supervisor;
	zero_supervisor_v1_backend_t supervisor_backend;
	native_image_v1_t child_image;
	alignas(8) uint8_t child_wire[ZERO_PAGE_SIZE];
	production_child_t provider;
	production_child_t client;
	production_child_t new_client;
	production_child_t *active_child;
	void (*actor_loop)(zero_registry_actor_v1_t *, uint64_t);
	supervisor_runtime_v1_token_t provider_token;
	uint64_t child_wire_size;
	uint64_t root_resource_domain;
	uint64_t boot_timestamp_ns;
	uint64_t next_client_identity;
	uint64_t next_descriptor_token;
	bool provider_spawned;
} production_state_t;

extern const uint8_t production_registry_child_start[];
extern const uint8_t production_registry_child_end[];

static_assert(sizeof(production_state_t)
	<= REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE);
static_assert(REGISTRY_ARENA_VADDR + REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE
	<= ACTOR_DESCRIPTOR_BUILD);
static_assert(ACTOR_DESCRIPTOR_BUILD + ZERO_PAGE_SIZE
	<= ACTOR_DESCRIPTOR_SCRATCH_BASE);

static __attribute__((noreturn)) void fail(uint64_t status) {
	char message[] = "zero: production init fail 00\n";
	static const char digits[] = "0123456789abcdef";
	message[27] = digits[(status >> 4) & 15];
	message[28] = digits[status & 15];
	(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)message,
		sizeof(message) - 1, 0, 0, 0, 0);
	process_exit(status);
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

static uint64_t monotonic_now(void *opaque) {
	production_state_t *state = opaque;
	int64_t now = zero_syscall6(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0, 0);
	return now >= 0 ? (uint64_t)now : state->boot_timestamp_ns;
}

static uint64_t endpoint_create(production_state_t *state, uint64_t owner) {
	syscall_endpoint_create_descriptor_v2_t descriptor = {
		.v1 = {
			.size = sizeof(descriptor),
			.version = 2,
			.queue_depth = 1,
			.maximum_inline_bytes = REGISTRY_V1_INLINE_MAX,
			.maximum_queued_inline_bytes = REGISTRY_V1_INLINE_MAX,
			.rights = CAP_RIGHT_ENDPOINT_ALL,
			.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		},
		.resource_domain = state->root_resource_domain,
		.lifetime_owner_process = owner,
	};
	int64_t handle = zero_endpoint_create_v2(&descriptor);
	if(handle < 0) fail(0xa0 + (uint64_t)-handle);
	return (uint64_t)handle;
}

static void child_descriptor_create(production_state_t *state,
		production_child_t *child, uint16_t role, uint64_t expected_generation,
		uint64_t nonce) {
	for(size_t slot = 0; slot < ZERO_REGISTRY_ACTOR_V1_MAX_ENROLLMENTS; slot++) {
		uintptr_t candidate = ACTOR_DESCRIPTOR_SCRATCH_BASE
			+ slot * ZERO_PAGE_SIZE;
		bool occupied = false;
		for(size_t i = 0; i < ZERO_REGISTRY_ACTOR_V1_MAX_ENROLLMENTS; i++)
			if(state->actor.enrollments[i].occupied
					&& state->actor.enrollments[i].descriptor_scratch_address
						== candidate) occupied = true;
		if(!occupied) {
			child->descriptor_scratch_address = candidate;
			break;
		}
	}
	if(child->descriptor_scratch_address == 0) fail(20);
	uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
		| CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_MEMORY_CREATE_SLICE
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE;
	int64_t memory = zero_memory_create(ZERO_PAGE_SIZE, rights,
		CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE);
	if(memory < 0) fail(20);
	child->descriptor_memory = (uint64_t)memory;
	if(zero_memory_map((uint64_t)memory, ACTOR_DESCRIPTOR_BUILD,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) fail(21);
	registry_v1_key_t key = {
		.name_length = 4,
		.interface_id = {1, 2, 3, 4},
		.name = {'p', 'i', 'n', 'g'},
	};
	size_t descriptor_size = 0;
	registry_v1_status_t status;
	if(role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER
			|| role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER_RESTART)
		status = registry_v1_serialize_publish_descriptor(&key, 1, 0, NULL, 0,
			1, 4, 4, nonce, expected_generation,
			(void *)ACTOR_DESCRIPTOR_BUILD, ZERO_PAGE_SIZE, &descriptor_size);
	else status = registry_v1_serialize_connect_descriptor(&key, 1, 0, NULL, 0,
		CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_CLOSE, 0, expected_generation,
		(void *)ACTOR_DESCRIPTOR_BUILD, ZERO_PAGE_SIZE, &descriptor_size);
	if(status != REGISTRY_V1_OK || descriptor_size == 0) fail(22);
	if(zero_memory_protect((uint64_t)memory, MEMORY_PROT_READ) != 0
			|| zero_memory_seal((uint64_t)memory, 0, ZERO_PAGE_SIZE,
				MEMORY_SEAL_NO_WRITE) != 0
			|| zero_memory_unmap((uint64_t)memory) != 0) fail(23);
	syscall_memory_slice_create_descriptor_t slice = {
		.size = sizeof(slice),
		.version = SYSCALL_ABI_VERSION,
		.parent_memory = (uint64_t)memory,
		.length = ZERO_PAGE_SIZE,
		.maximum_protections = MEMORY_PROT_READ,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
			| CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
	};
	int64_t slice_handle = zero_memory_slice_create(&slice);
	if(slice_handle < 0) fail(0x80 + (uint64_t)-slice_handle);
	child->descriptor_slice = (uint64_t)slice_handle;
	child->descriptor_token = ++state->next_descriptor_token;
}

static int child_spawn(production_state_t *state, production_child_t *child,
		uint16_t role, uint64_t enrollment_identity, uint64_t expected_generation,
		uint64_t nonce, bool accept_post_start_error) {
	memset(child, 0, sizeof(*child));
	child->role = role;
	child->enrollment_identity = enrollment_identity;
	child_descriptor_create(state, child, role, expected_generation, nonce);
	child->request_receive = endpoint_create(state, 0);
	child->reply_send = endpoint_create(state, 0);
	zero_spawn_v1_context_t context = {
		.resource_domain = state->root_resource_domain,
		.process_rights = CAP_RIGHT_PROCESS_CREATE_THREAD
			| CAP_RIGHT_PROCESS_MAP_MEMORY
			| CAP_RIGHT_PROCESS_INSTALL_CAPABILITY
			| CAP_RIGHT_PROCESS_TERMINATE | CAP_RIGHT_PROCESS_INSPECT
			| CAP_RIGHT_PROCESS_WAIT | CAP_RIGHT_PROCESS_BIND_LIFETIME
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
		.process_capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.abi_identity = SYSCALL_ABI_IDENTITY_ZERO_NATIVE,
		.loader_staging_address = CHILD_LOADER_STAGING_VADDR,
	};
	spawn_v1_cap_install_t installs[3] = {
		{
			.source_handle = child->descriptor_memory,
			.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(zero_registry_child_bootstrap_v1_t,
				reserved[0]),
			.operation = SPAWN_V1_CAP_DERIVE,
			.expected_object_type = SPAWN_V1_OBJECT_MEMORY,
		},
		{
			.source_handle = child->request_receive,
			.rights = CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(zero_registry_child_bootstrap_v1_t,
				request_send_endpoint),
			.operation = SPAWN_V1_CAP_DERIVE,
			.expected_object_type = SPAWN_V1_OBJECT_ENDPOINT,
		},
		{
			.source_handle = child->reply_send,
			.rights = CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(zero_registry_child_bootstrap_v1_t,
				reply_receive_endpoint),
			.operation = SPAWN_V1_CAP_DERIVE,
			.expected_object_type = SPAWN_V1_OBJECT_ENDPOINT,
		},
	};
	zero_registry_child_bootstrap_v1_t bootstrap = {
		.magic = ZERO_REGISTRY_CHILD_BOOTSTRAP_V1_MAGIC,
		.version = 1,
		.role = role,
		.descriptor_token = child->descriptor_token,
		.expected_generation = role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER
			|| role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER_RESTART
			? expected_generation + 1 : expected_generation,
		.control_address = CHILD_DESCRIPTOR_VADDR,
		.reserved = {0, expected_generation},
	};
	state->active_child = child;
	spawn_v1_request_t request = {
		.image_bytes = state->child_wire,
		.image_size = state->child_wire_size,
		.image = &state->child_image,
		.audit_cookie = role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER
			|| role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER_RESTART
			? PROVIDER_AUDIT_COOKIE : CLIENT_AUDIT_COOKIE,
		.stack_address = CHILD_STACK_BASE,
		.stack_size = ZERO_PAGE_SIZE,
		.stack_pointer = CHILD_STACK_BASE + ZERO_PAGE_SIZE - 16,
		.bootstrap_address = CHILD_BOOTSTRAP_VADDR,
		.bootstrap_bytes = &bootstrap,
		.bootstrap_size = sizeof(bootstrap),
		.cap_installs = installs,
		.cap_install_count = 3,
	};
	spawn_v1_transaction_t transaction;
	spawn_v1_transaction_init(&transaction);
	spawn_v1_result_t result;
	spawn_v1_status_t spawn_status = spawn_v1_transaction_run(&transaction,
		&request, &zero_spawn_v1_syscall_ops, &context, &result);
	if(spawn_status != SPAWN_V1_OK && !(accept_post_start_error
			&& spawn_status == SPAWN_V1_POST_START_ERROR))
		fail(25 + result.failure_stage);
	state->active_child = NULL;
	child->spawn = result;
	if(result.installed_capability_count != 3) fail(33);
	zero_registry_actor_v1_enrollment_t enrollment = {
		.identity = enrollment_identity,
		.process_install_capability = result.process_handle,
		.request_receive_endpoint = child->request_receive,
		.reply_send_endpoint = child->reply_send,
		.descriptor_slice = child->descriptor_slice,
		.descriptor_memory = child->descriptor_memory,
		.descriptor_token = child->descriptor_token,
		.descriptor_scratch_address = child->descriptor_scratch_address,
		.descriptor_size = ZERO_PAGE_SIZE,
		.provider = role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER
			|| role == ZERO_REGISTRY_CHILD_ROLE_PROVIDER_RESTART,
	};
	if(zero_registry_actor_v1_enroll(&state->actor, &enrollment)
			!= REGISTRY_V1_OK) fail(34);
	return result.post_start_failure
		? (result.operation_error != 0 ? result.operation_error : -SYSCALL_EIO)
		: 0;
}

static int supervisor_spawn(void *opaque,
		const supervisor_runtime_v1_spawn_request_t *request,
		supervisor_runtime_v1_spawn_result_t *out_result) {
	production_state_t *state = opaque;
	uint16_t role = request->listener_plan.previous_generation == 0
		? ZERO_REGISTRY_CHILD_ROLE_PROVIDER
		: ZERO_REGISTRY_CHILD_ROLE_PROVIDER_RESTART;
	int operation_error = child_spawn(state, &state->provider, role,
		request->enrollment_identity, request->listener_plan.previous_generation,
		request->instance_nonce, true);
	*out_result = (supervisor_runtime_v1_spawn_result_t) {
		.process_handle = state->provider.spawn.process_handle,
		.process_identity = state->provider.spawn.process_identity,
		.handle_count = state->provider.spawn.cleanup_handle_count,
		.started = state->provider.spawn.started,
	};
	memcpy(out_result->handles, state->provider.spawn.cleanup_handles,
		out_result->handle_count * sizeof(out_result->handles[0]));
	state->provider_spawned = true;
	return operation_error != 0 ? operation_error
		: SUPERVISOR_RUNTIME_V1_OP_COMPLETE;
}

static int supervisor_terminate(void *opaque, uint64_t process_handle) {
	(void)opaque;
	return (int)zero_process_terminate(process_handle, 0);
}

static void supervisor_orphan(void *opaque,
		const supervisor_runtime_v1_spawn_result_t *result) {
	(void)opaque;
	bool terminate_terminal = false;
	for(;;) {
		if(!terminate_terminal) {
			int error = (int)zero_process_terminate(result->process_handle, 66);
			terminate_terminal = error == 0 || error == -SYSCALL_EALREADY
				|| error == -SYSCALL_ESRCH || error == -SYSCALL_EPIPE
				|| error == -SYSCALL_EKEYREVOKED;
		}
		syscall_process_wait_descriptor_t wait = {
			.size = sizeof(wait), .version = SYSCALL_ABI_VERSION,
			.flags = SYSCALL_PROCESS_WAIT_NONBLOCK, .deadline_ns = 0,
		};
		int error = (int)zero_process_wait(result->process_handle, &wait);
		if(error == 0 || error == -SYSCALL_ESRCH || error == -SYSCALL_EPIPE
				|| error == -SYSCALL_EKEYREVOKED) break;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	for(uint32_t i = 0; i < result->handle_count; i++)
		if(result->handles[i] != 0) (void)zero_cap_close(result->handles[i]);
	(void)zero_cap_close(result->process_handle);
}

static int supervisor_wait_poll(void *opaque, uint64_t process_handle,
		supervisor_runtime_v1_token_t token,
		syscall_process_exit_record_t *out_record) {
	production_state_t *state = opaque;
	return zero_supervisor_v1_process_wait_poll(&state->supervisor_backend,
		process_handle, token, out_record);
}

static int supervisor_provider_dead(void *opaque, uint64_t identity,
		uint32_t reason) {
	production_state_t *state = opaque;
	if(zero_registry_actor_v1_maintenance(&state->actor) != 0)
		return -SYSCALL_EIO;
	registry_v1_status_t status = zero_registry_actor_v1_provider_dead(
		&state->actor, identity, (uint16_t)reason);
	return status == REGISTRY_V1_OK ? 0 : -SYSCALL_EIO;
}

static int supervisor_unenroll(void *opaque, uint64_t identity) {
	production_state_t *state = opaque;
	if(zero_registry_actor_v1_maintenance(&state->actor) != 0)
		return -SYSCALL_EIO;
	registry_v1_status_t status = zero_registry_actor_v1_unenroll(&state->actor,
		identity);
	return status == REGISTRY_V1_OK ? 0 : -SYSCALL_EIO;
}

static int supervisor_close(void *opaque, uint64_t handle) {
	(void)opaque;
	return (int)zero_cap_close(handle);
}

static void supervisor_poll_until(production_state_t *state,
		supervisor_runtime_v1_state_t expected) {
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		uint32_t progressed;
		if(supervisor_runtime_v1_poll(&state->supervisor, 1, &progressed)
				!= SUPERVISOR_RUNTIME_V1_OK) fail(40);
		if(state->supervisor.slots[0].state == expected) return;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	fail(41);
}

static bool actor_cleanup_pending(const zero_registry_actor_v1_t *actor) {
	for(size_t i = 0; i < ZERO_REGISTRY_ACTOR_V1_MAX_CLEANUP_DEBTS; i++)
		if(actor->cleanup_debts[i].handle != 0) return true;
	return false;
}

static void actor_cleanup_drain(production_state_t *state, uint64_t failure) {
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		if(zero_registry_actor_v1_maintenance(&state->actor) != 0) fail(failure);
		if(!actor_cleanup_pending(&state->actor)) return;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	fail(failure + 1);
}

static void close_handle(uint64_t *handle, uint64_t failure) {
	if(!*handle) return;
	if(zero_cap_close(*handle) != 0) fail(failure);
	*handle = 0;
}

static syscall_process_exit_record_t child_wait(production_state_t *state,
		production_child_t *child, uint64_t audit_cookie, uint64_t failure) {
	syscall_process_wait_descriptor_t wait;
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		wait = (syscall_process_wait_descriptor_t) {
			.size = sizeof(wait),
			.version = SYSCALL_ABI_VERSION,
			.flags = SYSCALL_PROCESS_WAIT_NONBLOCK,
		};
		int64_t result = zero_process_wait(child->spawn.process_handle, &wait);
		if(result == 0) break;
		if(result != -SYSCALL_EAGAIN && result != -SYSCALL_ETIMEDOUT)
			fail(0xb0 + (uint64_t)-result);
		if(zero_registry_actor_v1_maintenance(&state->actor) != 0)
			fail(failure + 1);
		if(i + 1 == PRODUCTION_POLL_LIMIT) fail(failure + 2);
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	if(wait.exit_record.record_size != SYSCALL_PROCESS_EXIT_RECORD_V1_SIZE
			|| wait.exit_record.record_version
				!= SYSCALL_PROCESS_EXIT_RECORD_VERSION
			|| (wait.exit_record.reason != SYSCALL_PROCESS_EXIT_REASON_NORMAL
				&& wait.exit_record.reason
					!= SYSCALL_PROCESS_EXIT_REASON_TERMINATED)) fail(0xc0);
	if(wait.exit_record.status != 0) fail(failure);
	if(wait.exit_record.process_identity != child->spawn.process_identity)
		fail(0xc9);
	if(wait.exit_record.audit_cookie != audit_cookie) fail(0xca);
	return wait.exit_record;
}

static void production_child_finish(production_state_t *state,
		production_child_t *child, uint64_t audit_cookie, uint64_t failure) {
	(void)child_wait(state, child, audit_cookie, failure);
	if(zero_registry_actor_v1_unenroll(&state->actor,
			child->enrollment_identity) != REGISTRY_V1_OK) fail(failure + 1);
	actor_cleanup_drain(state, failure + 2);
	child->request_receive = 0;
	child->reply_send = 0;
	child->descriptor_slice = 0;
	child->descriptor_memory = 0;
	for(uint32_t i = 0; i < child->spawn.cleanup_handle_count; i++)
		close_handle(&child->spawn.cleanup_handles[i], failure + 4);
	close_handle(&child->spawn.process_handle, failure + 5);
	memset(child, 0, sizeof(*child));
}

static void child_terminate(production_child_t *child, uint64_t failure) {
	int64_t result = zero_process_terminate(child->spawn.process_handle, 0);
	if(result != 0 && result != -SYSCALL_EALREADY && result != -SYSCALL_ESRCH
			&& result != -SYSCALL_EPIPE && result != -SYSCALL_EKEYREVOKED)
		fail(failure);
}

static supervisor_runtime_v1_token_t supervisor_wait_restart_provider(
		production_state_t *state) {
	supervisor_runtime_v1_slot_t *slot = &state->supervisor.slots[0];
	supervisor_runtime_v1_token_t token = {
		.slot = 0,
		.incarnation = slot->incarnation,
	};
	if(supervisor_runtime_v1_fault(&state->supervisor, token,
			SYSCALL_PROCESS_EXIT_REASON_TERMINATED) != SUPERVISOR_RUNTIME_V1_OK)
		fail(0x6f);
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		uint32_t progressed;
		if(supervisor_runtime_v1_poll(&state->supervisor, 1, &progressed)
				!= SUPERVISOR_RUNTIME_V1_OK) fail(0x70);
		if(slot->state == SUPERVISOR_RUNTIME_V1_RECONCILING) break;
		if(i + 1 == PRODUCTION_POLL_LIMIT) fail(0x71);
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	if(!slot->exit_recorded
			|| slot->exit_record.reason != SYSCALL_PROCESS_EXIT_REASON_TERMINATED
			|| slot->exit_record.status != 0
			|| slot->exit_record.process_identity != slot->process_identity
			|| slot->exit_record.audit_cookie != PROVIDER_AUDIT_COOKIE)
		fail(0x72);
	if(supervisor_runtime_v1_stop(&state->supervisor, token)
			!= SUPERVISOR_RUNTIME_V1_OK) fail(0x73);
	return token;
}

static void supervisor_finish_restart_provider(production_state_t *state,
		supervisor_runtime_v1_token_t token) {
	supervisor_runtime_v1_slot_t *slot = &state->supervisor.slots[0];
	(void)token;
	supervisor_poll_until(state, SUPERVISOR_RUNTIME_V1_STOPPED);
	actor_cleanup_drain(state, 0x74);
	if(slot->occupied || slot->process_handle != 0) fail(0x76);
}

static void supervisor_provider_dead_only(production_state_t *state) {
	supervisor_runtime_v1_slot_t *slot = &state->supervisor.slots[0];
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		uint32_t progressed;
		if(supervisor_runtime_v1_poll(&state->supervisor, 1, &progressed)
				!= SUPERVISOR_RUNTIME_V1_OK) fail(0x77);
		if(slot->provider_dead_done) return;
		if(i + 1 == PRODUCTION_POLL_LIMIT) fail(0x78);
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
}

static void wait_for_request(const production_child_t *child) {
	for(uint32_t i = 0; i < 10000; i++) {
		syscall_endpoint_inspect_descriptor_t inspect = {
			.size = sizeof(inspect),
			.version = SYSCALL_ABI_VERSION,
		};
		if(zero_endpoint_inspect(child->request_receive, &inspect) != 0) fail(42);
		if(inspect.queue_count != 0) return;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	fail(44);
}

static void build_child_image(production_state_t *state) {
	size_t child_size = production_registry_child_end
		- production_registry_child_start;
	size_t data_offset = NATIVE_IMAGE_V1_HEADER_SIZE
		+ NATIVE_IMAGE_V1_SEGMENT_RECORD_SIZE;
	if(child_size == 0 || data_offset + child_size > sizeof(state->child_wire))
		fail(10);
	uint8_t *wire = state->child_wire;
	((uint32_t *)wire)[0] = NATIVE_IMAGE_V1_MAGIC;
	((uint16_t *)wire)[2] = NATIVE_IMAGE_V1_VERSION;
	((uint64_t *)wire)[1] = data_offset + child_size;
	((uint64_t *)wire)[2] = CHILD_CODE_VADDR;
	((uint32_t *)wire)[6] = 1;
	((uint32_t *)wire)[7] = NATIVE_IMAGE_V1_HEADER_SIZE;
	uint8_t *record = wire + NATIVE_IMAGE_V1_HEADER_SIZE;
	((uint64_t *)record)[0] = CHILD_CODE_VADDR;
	((uint64_t *)record)[1] = ZERO_PAGE_SIZE;
	((uint64_t *)record)[2] = data_offset;
	((uint64_t *)record)[3] = child_size;
	((uint32_t *)record)[8] = NATIVE_IMAGE_V1_PROT_RX;
	memcpy(wire + data_offset, production_registry_child_start, child_size);
	state->child_wire_size = data_offset + child_size;
	native_image_v1_policy_t policy = {
		.virtual_address_min = ZERO_USER_VADDR_MIN,
		.virtual_address_max = ZERO_USER_VADDR_MAX,
		.page_size = ZERO_PAGE_SIZE,
	};
	if(native_image_v1_parse(wire, state->child_wire_size, &policy,
			&state->child_image) != NATIVE_IMAGE_V1_OK) fail(11);
}

__attribute__((noreturn)) void init_main(
		const zero_production_bootstrap_v1_t *block, size_t size) {
	if(!bootstrap_valid(block, size)) fail(1);
	uint64_t arena_size = REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE;
	int64_t arena = zero_memory_create(arena_size,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0);
	if(arena < 0 || zero_memory_map((uint64_t)arena, REGISTRY_ARENA_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) fail(2);
	if(zero_cap_close((uint64_t)arena) != 0) fail(3);
	production_state_t *state = (void *)REGISTRY_ARENA_VADDR;
	memset(state, 0, sizeof(*state));
	state->root_resource_domain = block->root_resource_domain;
	state->boot_timestamp_ns = block->boot_timestamp_ns;
	state->next_client_identity = 0x2000;
	state->next_descriptor_token = 0x9000;
	state->actor_loop = zero_registry_actor_v1_loop;
	build_child_image(state);
	zero_registry_actor_v1_init(&state->actor, block->boot_generation,
		block->root_resource_domain);
	zero_supervisor_v1_backend_init(&state->supervisor_backend, NULL, NULL);
	supervisor_runtime_v1_ops_t ops = {
		.spawn = supervisor_spawn,
		.process_wait_poll = supervisor_wait_poll,
		.process_terminate = supervisor_terminate,
		.registry_provider_dead = supervisor_provider_dead,
		.registry_unenroll = supervisor_unenroll,
		.close_handle = supervisor_close,
		.orphan_reconcile = supervisor_orphan,
		.monotonic_now_ns = monotonic_now,
	};
	supervisor_runtime_v1_config_t config = {
		.slot_count = 1,
		.restart_budget = 2,
		.base_backoff_ns = 0,
		.maximum_backoff_ns = 0,
		.stable_after_ns = UINT64_MAX,
		.enrollment_identity_seed = PROVIDER_ENROLLMENT_SEED,
		.nonce_seed = PROVIDER_NONCE_SEED,
	};
	if(supervisor_runtime_v1_init(&state->supervisor, &config, &ops, state)
			!= SUPERVISOR_RUNTIME_V1_OK
			|| supervisor_runtime_v1_start(&state->supervisor, 0,
				PROVIDER_SERVICE_COOKIE, &state->provider_token)
				!= SUPERVISOR_RUNTIME_V1_OK) fail(4);
	supervisor_poll_until(state, SUPERVISOR_RUNTIME_V1_RUNNING_UNPUBLISHED);
	wait_for_request(&state->provider);
	if(zero_registry_actor_v1_process_one(&state->actor,
			state->provider.enrollment_identity) != 0
			|| supervisor_runtime_v1_mark_published(&state->supervisor,
				state->provider_token) != SUPERVISOR_RUNTIME_V1_OK) fail(5);
	(void)child_spawn(state, &state->client, ZERO_REGISTRY_CHILD_ROLE_CLIENT,
		++state->next_client_identity, 1, 0, false);
	wait_for_request(&state->client);
	if(zero_registry_actor_v1_process_one(&state->actor,
			state->client.enrollment_identity) != 0) fail(6);
	if(supervisor_runtime_v1_fault(&state->supervisor, state->provider_token,
			SYSCALL_PROCESS_EXIT_REASON_TERMINATED) != SUPERVISOR_RUNTIME_V1_OK)
		fail(7);
	supervisor_poll_until(state, SUPERVISOR_RUNTIME_V1_RUNNING_UNPUBLISHED);
	wait_for_request(&state->provider);
	if(zero_registry_actor_v1_process_one(&state->actor,
			state->provider.enrollment_identity) != 0
			|| state->actor.core.publications[0].generation != 2) fail(8);
	(void)child_spawn(state, &state->new_client,
		ZERO_REGISTRY_CHILD_ROLE_CLIENT_NEW, ++state->next_client_identity, 2, 0,
		false);
	wait_for_request(&state->new_client);
	if(zero_registry_actor_v1_process_one(&state->actor,
			state->new_client.enrollment_identity) != 0) fail(9);
	production_child_finish(state, &state->new_client, CLIENT_AUDIT_COOKIE, 0x60);
	supervisor_runtime_v1_token_t restart_token =
		supervisor_wait_restart_provider(state);
	supervisor_provider_dead_only(state);
	child_terminate(&state->client, 0x67);
	production_child_finish(state, &state->client, CLIENT_AUDIT_COOKIE, 0x68);
	supervisor_finish_restart_provider(state, restart_token);
	static const char lifecycle[] = "zero: production lifecycle verified\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)lifecycle,
			sizeof(lifecycle) - 1, 0, 0, 0, 0)
			!= (int64_t)(sizeof(lifecycle) - 1)) fail(49);
	static const char ready[] = "zero: production init ready\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)ready, sizeof(ready) - 1,
			0, 0, 0, 0) != (int64_t)(sizeof(ready) - 1)) fail(50);
	for(;;) {
		uint32_t progressed;
		if(supervisor_runtime_v1_poll(&state->supervisor, 1, &progressed)
				!= SUPERVISOR_RUNTIME_V1_OK
				|| zero_registry_actor_v1_maintenance(&state->actor) != 0) fail(51);
		for(uint32_t i = 0; i < PRODUCTION_IDLE_YIELDS; i++)
			(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
}
