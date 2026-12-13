#include <service/experimental/registry_actor.h>
#include <zero/runtime.h>
#include <service/experimental/supervisor_backend.h>
#include <zero/experimental/device_syscall.h>
#include <zero/experimental/construction_syscall.h>
#include <zero/experimental/endpoint_syscall.h>
#include <zero/experimental/memory_slice_syscall.h>
#include <zero/experimental/wait_syscall.h>
#include <service/experimental/spawn.h>
#include <service/experimental/spawn_runtime.h>
#include <service/experimental/serial.h>
#include <zero/experimental/native_image.h>
#include <service/experimental/supervisor_runtime.h>
#include <service/experimental/registry_wire_codec.h>

#define CHILD_CODE_VADDR 0x0000000000400000ULL
#define CHILD_BOOTSTRAP_VADDR 0x0000000000500000ULL
#define CHILD_DESCRIPTOR_VADDR 0x0000000000600000ULL
#define CHILD_LOADER_STAGING_VADDR 0x0000000000610000ULL
#define CHILD_STACK_BASE 0x00007fffffdfc000ULL
#define PRODUCTION_REGISTRY_ARENA_VADDR 0x0000000000700000ULL
#define PRODUCTION_REGISTRY_ARENA_PAGES 32ULL
#define COM2_SERVICE_VADDR \
	(PRODUCTION_REGISTRY_ARENA_VADDR + (PRODUCTION_REGISTRY_ARENA_PAGES - 1) * ZERO_PAGE_SIZE)
#define ACTOR_DESCRIPTOR_BUILD 0x0000000000880000ULL
#define ACTOR_DESCRIPTOR_SCRATCH_BASE 0x0000000000890000ULL

#define BOOTSTRAP_AUDIT_COOKIE 0x5048494e49543031ULL
#define PROVIDER_AUDIT_COOKIE 0x50524f5649444552ULL
#define CLIENT_AUDIT_COOKIE 0x434c49454e543031ULL
#define PROVIDER_SERVICE_COOKIE 0x50524f565f5631ULL
#define COM2_SERVICE_COOKIE 0x434f4d325f5631ULL
#define PRODUCTION_SUPERVISOR_SLOT_PING 0U
#define PRODUCTION_SUPERVISOR_SLOT_COM2 1U
#define PRODUCTION_WAITSET_ENDPOINT_KIND 1U
#define PRODUCTION_WAITSET_PROCESS_KIND 2U
#define PROVIDER_ENROLLMENT_SEED 0x1000ULL
#define PROVIDER_NONCE_SEED 0x7000ULL
#define PRODUCTION_POLL_LIMIT 100000U

typedef struct production_child {
	spawn_result_t spawn;
	uint64_t request_receive;
	uint64_t reply_send;
	uint64_t descriptor_slice;
	uint64_t descriptor_memory;
	uint64_t descriptor_token;
	uint64_t enrollment_identity;
	uintptr_t descriptor_scratch_address;
	uint16_t role;
} production_child_t;

typedef struct production_state production_state_t;


struct production_state {
	zero_experimental_registry_actor_t actor;
	supervisor_runtime_t supervisor;
	zero_experimental_supervisor_backend_t supervisor_backend;
	zero_experimental_native_image_t child_image;
	alignas(8) uint8_t child_wire[ZERO_PAGE_SIZE];
	production_child_t provider;
	production_child_t client;
	production_child_t new_client;
	production_child_t *active_child;
	void (*actor_loop)(zero_experimental_registry_actor_t *, uint64_t);
	supervisor_runtime_token_t provider_token;
	uint64_t child_wire_size;
	uint64_t root_quota_domain;
	uint64_t boot_timestamp_ns;
	uint64_t next_client_identity;
	uint64_t next_descriptor_token;
	uint64_t provider_dead_cleanup_identity;
	uint64_t unenroll_cleanup_identity;
	uint64_t service_waitset;
	uint64_t report_address;
	uint64_t report_capacity;
	bool provider_spawned;
};

extern const uint8_t production_registry_child_start[];
extern const uint8_t production_registry_child_end[];


static_assert(sizeof(production_state_t)
	<= (PRODUCTION_REGISTRY_ARENA_PAGES - 1) * ZERO_PAGE_SIZE);
static_assert(PRODUCTION_REGISTRY_ARENA_VADDR + PRODUCTION_REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE
	<= ACTOR_DESCRIPTOR_BUILD);
static_assert(ACTOR_DESCRIPTOR_BUILD + ZERO_PAGE_SIZE
	<= ACTOR_DESCRIPTOR_SCRATCH_BASE);

static bool actor_cleanup_pending(const zero_experimental_registry_actor_t *actor);

/* 本进程与其子进程共用的 contract identity。
 *
 * 它必须**只有一个定义**：原先它被写成两份字面量（supervisor config 与 registry
 * child 的 request），而 COM2 设备 child 的 request 漏了它 —— 整体赋值会把该字段
 * 清零，零值身份会被 zero_contract_identity_valid() 拒绝，使
 * spawn_transaction_begin() 直接返回 SPAWN_INVALID_ARGUMENT。
 * 见 doc/status/current_todo.md 的"已知红 Gate"。 */
static const zero_experimental_contract_identity_t production_contract_identity = {
	.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
	.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
	.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
	.supervisor_incarnation = 1,
	.issuer_identity = 0x3301,
	.package_digest = { 0x81, 0x82, 0x83, 0x84 },
};

static __attribute__((noreturn)) void fail(uint64_t status) {
	/* 失败证据是 exit status(typed main_status)，不是串口文本：内核已无日志通道。 */
	process_exit(status);
}

/*
 * 自述槽位：写"最后到达的阶段"，Kernel 在 main thread 终止时原样带出。
 * size 必须最后写，Kernel 以 acquire 读，前面的字节由 release 保证可比。
 */
static void report_stage(production_state_t *state, const char *text,
		size_t length) {
	if(!state || !state->report_address
			|| state->report_capacity < ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET + 1)
		return;
	uint8_t *base = (uint8_t *)(uintptr_t)state->report_address;
	size_t capacity = state->report_capacity
		- ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET;
	if(length > capacity) length = capacity;
	for(size_t index = 0; index < length; ++index)
		base[ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET + index]
			= (uint8_t)text[index];
	__atomic_store_n(
		(uint64_t *)(base + ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_SIZE_OFFSET),
		(uint64_t)length, __ATOMIC_RELEASE);
}

#define REPORT_STAGE(state, text) report_stage((state), (text), sizeof(text) - 1)

static uint64_t monotonic_now(void *opaque) {
	production_state_t *state = opaque;
	int64_t now = zero_syscall6(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0, 0);
	return now >= 0 ? (uint64_t)now : state->boot_timestamp_ns;
}

static uint64_t endpoint_create(production_state_t *state, uint64_t owner) {
	zero_experimental_endpoint_create_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
		.queue_depth = 1,
		.maximum_inline_bytes = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX,
		.maximum_queued_inline_bytes = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX,
		.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.quota_domain = state->root_quota_domain,
		.lifetime_owner_process = owner,
	};
	int64_t handle = zero_experimental_endpoint_create(&descriptor);
	if(handle < 0) fail(0xa0 + (uint64_t)-handle);
	return (uint64_t)handle;
}

static void registry_descriptor_create(production_state_t *state,
		uint64_t *descriptor_memory, uint64_t *descriptor_slice,
		uint64_t *descriptor_token, uintptr_t *descriptor_scratch_address,
		bool provider, const registry_key_t *key, uint32_t maximum_inline_bytes,
		uint64_t expected_generation, uint64_t nonce) {
	for(size_t slot = 0; slot < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS; slot++) {
		uintptr_t candidate = ACTOR_DESCRIPTOR_SCRATCH_BASE
			+ slot * ZERO_PAGE_SIZE;
		bool occupied = false;
		for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS; i++)
			if(state->actor.enrollments[i].occupied
					&& state->actor.enrollments[i].descriptor_scratch_address
						== candidate) occupied = true;
		if(!occupied) {
			*descriptor_scratch_address = candidate;
			break;
		}
	}
	if(*descriptor_scratch_address == 0) fail(20);
	uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
		| CAP_RIGHT_MEMORY_SEAL
		| ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE;
	int64_t memory = zero_memory_create(ZERO_PAGE_SIZE, rights,
		CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE);
	if(memory < 0) fail(20);
	*descriptor_memory = (uint64_t)memory;
	if(zero_memory_map((uint64_t)memory, ACTOR_DESCRIPTOR_BUILD,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) fail(21);
	size_t descriptor_size = 0;
	zero_experimental_registry_wire_v1_status_t status;
	if(provider)
		status = zero_experimental_registry_wire_v1_serialize_publish_descriptor(key, 1, 0, NULL, 0,
			1, maximum_inline_bytes, maximum_inline_bytes, nonce, expected_generation,
			(void *)ACTOR_DESCRIPTOR_BUILD, ZERO_PAGE_SIZE, &descriptor_size);
	else status = zero_experimental_registry_wire_v1_serialize_connect_descriptor(key, 1, 0, NULL, 0,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | CAP_RIGHT_CLOSE, 0,
		expected_generation,
		(void *)ACTOR_DESCRIPTOR_BUILD, ZERO_PAGE_SIZE, &descriptor_size);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK
			|| descriptor_size == 0) fail(22);
	if(zero_memory_protect((uint64_t)memory, MEMORY_PROT_READ) != 0
			|| zero_memory_seal((uint64_t)memory, 0, ZERO_PAGE_SIZE,
				MEMORY_SEAL_NO_WRITE) != 0
			|| zero_memory_unmap((uint64_t)memory) != 0) fail(23);
	zero_experimental_memory_slice_create_descriptor_t slice = {
		.size = sizeof(slice),
		.version = ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH,
		.parent_memory = (uint64_t)memory,
		.length = ZERO_PAGE_SIZE,
		.maximum_protections = MEMORY_PROT_READ,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
			| CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
	};
	int64_t slice_handle = zero_experimental_memory_slice_create(&slice);
	if(slice_handle < 0) fail(0x80 + (uint64_t)-slice_handle);
	*descriptor_slice = (uint64_t)slice_handle;
	*descriptor_token = ++state->next_descriptor_token;
}

static void child_descriptor_create(production_state_t *state,
		production_child_t *child, uint16_t role, uint64_t expected_generation,
		uint64_t nonce) {
	registry_key_t key;
	uint32_t maximum_inline_bytes;
	if(role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT
			|| role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_STALE_CLIENT
			|| role
				== ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT_SECOND
			|| role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_MALFORMED) {
		key = (registry_key_t) {
			.name_length = 11,
			.interface_id = {0x73, 0x65, 0x72, 0x69, 0x61, 0x6c, 0x01},
			.name = {'s', 'e', 'r', 'i', 'a', 'l', '/', 'c', 'o', 'm', '2'},
		};
		maximum_inline_bytes = 32;
	} else {
		key = (registry_key_t) {
			.name_length = 4,
			.interface_id = {1, 2, 3, 4},
			.name = {'p', 'i', 'n', 'g'},
		};
		maximum_inline_bytes = 4;
	}
	bool provider = role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER
		|| role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER_RESTART;
	registry_descriptor_create(state, &child->descriptor_memory,
		&child->descriptor_slice, &child->descriptor_token,
		&child->descriptor_scratch_address, provider, &key,
		maximum_inline_bytes, expected_generation, nonce);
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
	zero_spawn_context_t context = {
		.quota_domain = state->root_quota_domain,
		.process_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
		.process_capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.thread_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
			| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE
			| CAP_RIGHT_REVOKE,
		.thread_capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.abi_identity =
			ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
		.loader_staging_address = CHILD_LOADER_STAGING_VADDR,
	};
	spawn_cap_install_t installs[3] = {
		{
			.source_handle = child->descriptor_memory,
			.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(zero_experimental_registry_child_bootstrap_t,
				reserved[0]),
			.operation = SPAWN_CAP_DERIVE,
			.expected_object_type = SPAWN_OBJECT_MEMORY,
		},
		{
			.source_handle = child->request_receive,
			.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(zero_experimental_registry_child_bootstrap_t,
				request_send_endpoint),
			.operation = SPAWN_CAP_DERIVE,
			.expected_object_type = SPAWN_OBJECT_ENDPOINT,
		},
		{
			.source_handle = child->reply_send,
			.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(zero_experimental_registry_child_bootstrap_t,
				reply_receive_endpoint),
			.operation = SPAWN_CAP_DERIVE,
			.expected_object_type = SPAWN_OBJECT_ENDPOINT,
		},
	};
	zero_experimental_registry_child_bootstrap_t bootstrap = {
		.magic = ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_MAGIC,
		.version = ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_VERSION,
		.role = role,
		.descriptor_token = child->descriptor_token,
		.expected_generation = role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER
			|| role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER_RESTART
			? expected_generation + 1 : expected_generation,
		.control_address = CHILD_DESCRIPTOR_VADDR,
		.reserved = {0, expected_generation},
	};
	state->active_child = child;
	spawn_request_t request = {
		.contract_identity = production_contract_identity,
		.image_bytes = state->child_wire,
		.image_size = state->child_wire_size,
		.image = &state->child_image,
		.audit_cookie = role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER
			|| role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER_RESTART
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
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result;
	spawn_status_t spawn_status = spawn_transaction_run(&transaction,
		&request, &zero_spawn_syscall_ops, &context, &result);
	if(spawn_status != SPAWN_OK && !(accept_post_start_error
			&& spawn_status == SPAWN_POST_START_ERROR))
		fail(25 + result.failure_stage);
	state->active_child = NULL;
	child->spawn = result;
	if(result.installed_capability_count != 3) fail(33);
	zero_experimental_registry_actor_enrollment_t enrollment = {
		.contract_identity = result.contract_identity,
		.identity = enrollment_identity,
		.process_install_capability = result.process_handle,
		.request_receive_endpoint = child->request_receive,
		.reply_send_endpoint = child->reply_send,
		.descriptor_slice = child->descriptor_slice,
		.descriptor_memory = child->descriptor_memory,
		.descriptor_token = child->descriptor_token,
		.descriptor_scratch_address = child->descriptor_scratch_address,
		.descriptor_size = ZERO_PAGE_SIZE,
		.provider = role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER
			|| role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER_RESTART,
	};
	if(zero_experimental_registry_actor_enroll(&state->actor, &enrollment)
			!= REGISTRY_OK) fail(34);
	return result.post_start_failure
		? (result.operation_error != 0 ? result.operation_error : -SYSCALL_EIO)
		: 0;
}

static int supervisor_spawn(void *opaque,
		const supervisor_runtime_spawn_request_t *request,
		supervisor_runtime_spawn_result_t *out_result) {
	production_state_t *state = opaque;
	if(request->token.slot == PRODUCTION_SUPERVISOR_SLOT_COM2
			&& request->service_cookie == COM2_SERVICE_COOKIE) {
	}
	if(request->token.slot != PRODUCTION_SUPERVISOR_SLOT_PING
			|| request->service_cookie != PROVIDER_SERVICE_COOKIE)
		return -SYSCALL_EINVAL;
	uint16_t role = request->listener_plan.previous_generation == 0
		? ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER
		: ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER_RESTART;
	int operation_error = child_spawn(state, &state->provider, role,
		request->enrollment_identity, request->listener_plan.previous_generation,
		request->instance_nonce, true);
	*out_result = (supervisor_runtime_spawn_result_t) {
		.process_handle = state->provider.spawn.process_handle,
		.process_identity = state->provider.spawn.process_identity,
		.handle_count = state->provider.spawn.cleanup_handle_count,
		.started = state->provider.spawn.started,
	};
	out_result->contract_identity = request->contract_identity;
	out_result->contract_identity.target_process_identity =
		out_result->process_identity;
	memcpy(out_result->handles, state->provider.spawn.cleanup_handles,
		out_result->handle_count * sizeof(out_result->handles[0]));
	state->provider_spawned = true;
	return operation_error != 0 ? operation_error
		: SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static int supervisor_terminate(void *opaque, uint64_t process_handle) {
	(void)opaque;
	return (int)zero_experimental_construction_process_terminate(process_handle,
		0);
}

static void supervisor_orphan(void *opaque,
		const supervisor_runtime_spawn_result_t *result) {
	(void)opaque;
	bool terminate_terminal = false;
	for(;;) {
		if(!terminate_terminal) {
			int error = (int)zero_experimental_construction_process_terminate(
				result->process_handle, 66);
			terminate_terminal = error == 0 || error == -SYSCALL_EALREADY
				|| (error == -SYSCALL_EOBJCLOSED || error == -SYSCALL_EPEERDEAD) || error == -SYSCALL_EKEYREVOKED;
		}
		zero_experimental_wait_process_wait_descriptor_t wait = {
			.size = sizeof(wait),
			.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
			.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK,
			.deadline_ns = 0,
		};
		int error = (int)zero_experimental_wait_process_wait(
			result->process_handle, &wait);
		if(error == 0 || (error == -SYSCALL_EOBJCLOSED || error == -SYSCALL_EPEERDEAD)
				|| error == -SYSCALL_EKEYREVOKED) break;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	for(uint32_t i = 0; i < result->handle_count; i++)
		if(result->handles[i] != 0) (void)zero_cap_close(result->handles[i]);
	(void)zero_cap_close(result->process_handle);
}

static int supervisor_wait_poll(void *opaque, uint64_t process_handle,
		supervisor_runtime_token_t token,
		uint64_t wait_generation,
		supervisor_exit_record_t *out_record) {
	production_state_t *state = opaque;
	return zero_experimental_supervisor_process_wait_poll(&state->supervisor_backend,
		process_handle, token, wait_generation, out_record);
}

static int supervisor_provider_dead(void *opaque, uint64_t identity,
		uint32_t reason) {
	production_state_t *state = opaque;
	if(zero_experimental_registry_actor_maintenance(&state->actor) != 0)
		return -SYSCALL_EIO;
	if(state->provider_dead_cleanup_identity != 0) {
		if(state->provider_dead_cleanup_identity != identity) return -SYSCALL_EBUSY;
		if(actor_cleanup_pending(&state->actor)) return -SYSCALL_EAGAIN;
		state->provider_dead_cleanup_identity = 0;
		return 0;
	}
	registry_status_t status = zero_experimental_registry_actor_provider_dead(
		&state->actor, identity, (uint16_t)reason);
	if(status != REGISTRY_OK) return -SYSCALL_EIO;
	state->provider_dead_cleanup_identity = identity;
	if(zero_experimental_registry_actor_maintenance(&state->actor) != 0)
		return -SYSCALL_EIO;
	if(actor_cleanup_pending(&state->actor)) return -SYSCALL_EAGAIN;
	state->provider_dead_cleanup_identity = 0;
	return 0;
}

static int supervisor_unenroll(void *opaque, uint64_t identity) {
	production_state_t *state = opaque;
	if(zero_experimental_registry_actor_maintenance(&state->actor) != 0)
		return -SYSCALL_EIO;
	if(state->unenroll_cleanup_identity != 0) {
		if(state->unenroll_cleanup_identity != identity) return -SYSCALL_EBUSY;
		if(actor_cleanup_pending(&state->actor)) return -SYSCALL_EAGAIN;
		state->unenroll_cleanup_identity = 0;
		return 0;
	}
	registry_status_t status = zero_experimental_registry_actor_unenroll(&state->actor,
		identity);
	if(status != REGISTRY_OK) return -SYSCALL_EIO;
	state->unenroll_cleanup_identity = identity;
	if(zero_experimental_registry_actor_maintenance(&state->actor) != 0)
		return -SYSCALL_EIO;
	if(actor_cleanup_pending(&state->actor)) return -SYSCALL_EAGAIN;
	state->unenroll_cleanup_identity = 0;
	return 0;
}

static int supervisor_service_reconcile(void *opaque,
		const supervisor_runtime_reconcile_request_t *request) {
	production_state_t *state = opaque;
	(void)state;
	if(request->token.slot == PRODUCTION_SUPERVISOR_SLOT_PING
			&& request->service_cookie == PROVIDER_SERVICE_COOKIE)
		return SUPERVISOR_RUNTIME_OP_COMPLETE;
	return -SYSCALL_EINVAL;
}

static int supervisor_close(void *opaque, uint64_t handle) {
	(void)opaque;
	return (int)zero_cap_close(handle);
}

static void supervisor_poll_until(production_state_t *state, uint32_t slot_index,
		supervisor_runtime_state_t expected) {
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		if(supervisor_runtime_step(&state->supervisor, slot_index, NULL)
				!= SUPERVISOR_RUNTIME_OK) fail(40);
		if(state->supervisor.slots[slot_index].state == expected) return;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	fail(41);
}

static bool actor_cleanup_pending(const zero_experimental_registry_actor_t *actor) {
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_CLEANUP_DEBTS; i++)
		if(actor->cleanup_debts[i].handle != 0) return true;
	return false;
}

static void actor_cleanup_drain(production_state_t *state, uint64_t failure) {
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		if(zero_experimental_registry_actor_maintenance(&state->actor) != 0) fail(failure);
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

static zero_experimental_wait_process_exit_record_t child_wait(
		production_state_t *state,
		production_child_t *child, uint64_t audit_cookie, uint64_t failure) {
	(void)state;
	zero_experimental_wait_process_wait_descriptor_t wait = {
		.size = sizeof(wait),
		.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		.deadline_ns = UINT64_MAX,
	};
	int64_t result = zero_experimental_wait_process_wait(
		child->spawn.process_handle, &wait);
	if(result != 0) fail(0xb0 + (uint64_t)-result);
	if(wait.exit_record.record_size
			!= ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_SIZE
			|| wait.exit_record.record_version
				!= ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
			|| (wait.exit_record.reason
				!= ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
				&& wait.exit_record.reason
					!= ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED))
		fail(0xc0);
	if(wait.exit_record.status != 0) fail(failure);
	if(wait.exit_record.process_identity != child->spawn.process_identity)
		fail(0xc9);
	if(wait.exit_record.audit_cookie != audit_cookie) fail(0xca);
	return wait.exit_record;
}

static uint64_t service_waitset_create(production_state_t *state) {
	zero_experimental_wait_waitset_create_descriptor_t create = {
		.size = ZERO_EXPERIMENTAL_WAIT_WAITSET_CREATE_DESCRIPTOR_SIZE,
		.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		.capacity = ZERO_PRODUCTION_DEVICE_ACCEPTANCE ? 4 : 2,
		.rights = ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL
			| ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT | CAP_RIGHT_CLOSE,
		.quota_domain = state->root_quota_domain,
	};
	int64_t waitset = zero_experimental_wait_waitset_create(&create);
	if(waitset < 0) fail(51);
	return (uint64_t)waitset;
}

static uint64_t service_waitset_registration(uint32_t slot, uint32_t kind) {
	return ((uint64_t)slot << 32) | kind;
}

static int service_waitset_bind_result(production_state_t *state, uint32_t slot,
		uint64_t request_receive, uint64_t process, bool *endpoint_bound,
		bool *process_bound) {
	if(!*endpoint_bound) {
		zero_experimental_wait_waitset_add_descriptor_t add = {
			.size = ZERO_EXPERIMENTAL_WAIT_WAITSET_ADD_DESCRIPTOR_SIZE,
			.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
			.registration_id = service_waitset_registration(slot,
				PRODUCTION_WAITSET_ENDPOINT_KIND),
			.source = request_receive,
			.source_kind = ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_READABLE,
		};
		int error = (int)zero_experimental_wait_waitset_add(state->service_waitset,
			&add);
		if(error != 0) return error;
		*endpoint_bound = true;
	}
	if(!*process_bound) {
		zero_experimental_wait_waitset_add_descriptor_t add = {
			.size = ZERO_EXPERIMENTAL_WAIT_WAITSET_ADD_DESCRIPTOR_SIZE,
			.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
			.registration_id = service_waitset_registration(slot,
				PRODUCTION_WAITSET_PROCESS_KIND),
			.source = process,
			.source_kind = ZERO_EXPERIMENTAL_WAIT_WAITSET_PROCESS_EXITED,
		};
		int error = (int)zero_experimental_wait_waitset_add(state->service_waitset,
			&add);
		if(error != 0) return error;
		*process_bound = true;
	}
	return 0;
}

static void service_waitset_bind(production_state_t *state, uint32_t slot,
		uint64_t request_receive, uint64_t process) {
	bool endpoint_bound = false;
	bool process_bound = false;
	if(service_waitset_bind_result(state, slot, request_receive, process,
			&endpoint_bound, &process_bound) != 0) fail(52);
}


static void service_waitset_block(production_state_t *state) {
	zero_experimental_wait_waitset_record_t records[2];
	zero_experimental_wait_waitset_wait_descriptor_t wait = {
		.size = ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_DESCRIPTOR_SIZE,
		.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		.deadline_ns = UINT64_MAX,
		.records_address = (uintptr_t)records,
		.record_capacity = 2,
	};
	if(zero_experimental_wait_waitset_wait(state->service_waitset, &wait) != 0)
		fail(54);
	for(uint32_t i = 0; i < wait.record_count; i++) {
		uint32_t slot = (uint32_t)(records[i].registration_id >> 32);
		uint32_t kind = (uint32_t)records[i].registration_id;
		if(slot >= state->supervisor.slot_count) fail(56);
		if(kind == PRODUCTION_WAITSET_ENDPOINT_KIND
				&& slot == PRODUCTION_SUPERVISOR_SLOT_PING) {
			int ret = zero_experimental_registry_actor_process_one(&state->actor,
				state->provider.enrollment_identity);
			if(ret != 0 && ret != -EAGAIN) fail(55);
		} else if(kind == PRODUCTION_WAITSET_ENDPOINT_KIND
				&& slot == PRODUCTION_SUPERVISOR_SLOT_COM2) {
		} else if(kind != PRODUCTION_WAITSET_PROCESS_KIND) fail(56);
	}
}

static bool supervisor_has_active_spawn(const production_state_t *state) {
	for(uint32_t i = 0; i < state->supervisor.slot_count; i++)
		if(state->supervisor.slots[i].occupied
				&& state->supervisor.slots[i].state
					== SUPERVISOR_RUNTIME_SPAWNING
				&& state->supervisor.slots[i].spawn_active) return true;
	return false;
}

static void production_child_finish(production_state_t *state,
		production_child_t *child, uint64_t audit_cookie, uint64_t failure) {
	(void)child_wait(state, child, audit_cookie, failure);
	if(zero_experimental_registry_actor_unenroll(&state->actor,
			child->enrollment_identity) != REGISTRY_OK) fail(failure + 1);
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
	int64_t result = zero_experimental_construction_process_terminate(
		child->spawn.process_handle, 0);
	if(result != 0 && result != -SYSCALL_EALREADY
			&& result != -SYSCALL_EOBJCLOSED && result != -SYSCALL_EPEERDEAD
			&& result != -SYSCALL_EKEYREVOKED)
		fail(failure);
}

static supervisor_runtime_token_t supervisor_wait_restart_provider(
		production_state_t *state) {
	supervisor_runtime_slot_t *slot
		= &state->supervisor.slots[PRODUCTION_SUPERVISOR_SLOT_PING];
	supervisor_runtime_token_t token = {
		.slot = PRODUCTION_SUPERVISOR_SLOT_PING,
		.incarnation = slot->incarnation,
	};
	if(supervisor_runtime_fault(&state->supervisor, token,
			SUPERVISOR_EXIT_REASON_TERMINATED) != SUPERVISOR_RUNTIME_OK)
		fail(0x6f);
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		uint32_t progressed;
		if(supervisor_runtime_poll(&state->supervisor, 1, &progressed)
				!= SUPERVISOR_RUNTIME_OK) fail(0x70);
		if(slot->state == SUPERVISOR_RUNTIME_RECONCILING) break;
		if(i + 1 == PRODUCTION_POLL_LIMIT) fail(0x71);
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	if(!slot->exit_recorded
			|| slot->exit_record.reason != SUPERVISOR_EXIT_REASON_TERMINATED
			|| slot->exit_record.status != 0
			|| slot->exit_record.process_identity != slot->process_identity
			|| slot->exit_record.audit_cookie != PROVIDER_AUDIT_COOKIE)
		fail(0x72);
	if(supervisor_runtime_stop(&state->supervisor, token)
			!= SUPERVISOR_RUNTIME_OK) fail(0x73);
	return token;
}

static void supervisor_finish_restart_provider(production_state_t *state,
		supervisor_runtime_token_t token) {
	supervisor_runtime_slot_t *slot = &state->supervisor.slots[token.slot];
	supervisor_poll_until(state, token.slot, SUPERVISOR_RUNTIME_STOPPED);
	actor_cleanup_drain(state, 0x74);
	if(slot->occupied || slot->process_handle != 0) fail(0x76);
}

static void supervisor_provider_dead_only(production_state_t *state) {
	supervisor_runtime_slot_t *slot
		= &state->supervisor.slots[PRODUCTION_SUPERVISOR_SLOT_PING];
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		uint32_t progressed;
		if(supervisor_runtime_poll(&state->supervisor, 1, &progressed)
				!= SUPERVISOR_RUNTIME_OK) fail(0x77);
		if(slot->provider_dead_done) return;
		if(i + 1 == PRODUCTION_POLL_LIMIT) fail(0x78);
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
}

static void wait_for_request(const production_child_t *child) {
	uint64_t request_receive = child->request_receive;
	for(uint32_t i = 0; i < 10000; i++) {
		zero_experimental_endpoint_inspect_descriptor_t inspect = {
			.size = sizeof(inspect),
			.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
		};
		if(zero_experimental_endpoint_inspect(request_receive, &inspect) != 0)
			fail(42);
		if(inspect.queue_count != 0) return;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	fail(44);
}

static bool registry_provider_generation(const production_state_t *state,
		uint64_t provider_identity, uint64_t generation) {
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		const registry_publication_t *publication
			= &state->actor.core.publications[i];
		if(publication->state == REGISTRY_PUBLICATION_LIVE
				&& publication->provider_identity == provider_identity)
			return publication->generation == generation;
	}
	return false;
}

static void build_child_image(production_state_t *state) {
	size_t child_size = production_registry_child_end
		- production_registry_child_start;
	size_t data_offset = ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE
		+ ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE;
	if(child_size == 0 || data_offset + child_size > sizeof(state->child_wire))
		fail(10);
	uint8_t *wire = state->child_wire;
	((uint32_t *)wire)[0] = ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC;
	((uint16_t *)wire)[2] = ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION;
	((uint64_t *)wire)[1] = data_offset + child_size;
	((uint64_t *)wire)[2] = CHILD_CODE_VADDR;
	((uint32_t *)wire)[6] = 1;
	((uint32_t *)wire)[7] =
		ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE;
	uint8_t *record = wire
		+ ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE;
	((uint64_t *)record)[0] = CHILD_CODE_VADDR;
	((uint64_t *)record)[1] = ZERO_PAGE_SIZE;
	((uint64_t *)record)[2] = data_offset;
	((uint64_t *)record)[3] = child_size;
	((uint32_t *)record)[8] = ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_RX;
	memcpy(wire + data_offset, production_registry_child_start, child_size);
	state->child_wire_size = data_offset + child_size;
	zero_experimental_native_image_policy_t policy = {
		.virtual_address_min = ZERO_USER_VADDR_MIN,
		.virtual_address_max = ZERO_USER_VADDR_MAX,
		.page_size = ZERO_PAGE_SIZE,
	};
	if(zero_experimental_native_image_parse_wire_v1(wire,
			state->child_wire_size, &policy, &state->child_image)
			!= ZERO_EXPERIMENTAL_NATIVE_IMAGE_OK) fail(11);
}


__attribute__((noreturn)) void init_main(
		const void *block, size_t size) {
	zero_experimental_construction_bootstrap_facts_t facts;
	if(zero_experimental_construction_bootstrap_open(block, size, &facts)
			!= 0 || facts.audit_cookie != BOOTSTRAP_AUDIT_COOKIE
			|| facts.page_size != ZERO_PAGE_SIZE
			|| facts.user_vaddr_min != ZERO_USER_VADDR_MIN
			|| facts.user_vaddr_max != ZERO_USER_VADDR_MAX)
		fail(1);
	uint64_t arena_size = PRODUCTION_REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE;
	int64_t arena = zero_memory_create(arena_size,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0);
	if(arena < 0 || zero_memory_map((uint64_t)arena, PRODUCTION_REGISTRY_ARENA_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) fail(2);
	if(zero_cap_close((uint64_t)arena) != 0) fail(3);
	production_state_t *state = (void *)PRODUCTION_REGISTRY_ARENA_VADDR;
	memset(state, 0, sizeof(*state));
	uint64_t report_address = 0, report_capacity = 0;
	if(zero_experimental_construction_bootstrap_root_report(block, size,
			&report_address, &report_capacity) == 0) {
		state->report_address = report_address;
		state->report_capacity = report_capacity;
	}
	REPORT_STAGE(state, "stage=state");
	state->root_quota_domain = facts.root_quota_domain;
	state->boot_timestamp_ns = facts.boot_timestamp_ns;
	state->next_client_identity = 0x2000;
	state->next_descriptor_token = 0x9000;
	state->actor_loop = zero_experimental_registry_actor_loop;
	zero_experimental_registry_actor_init(&state->actor, facts.boot_generation,
		facts.root_quota_domain);
	build_child_image(state);
	zero_experimental_supervisor_backend_init(&state->supervisor_backend, NULL,
		NULL);
	supervisor_runtime_ops_t ops = {
		.spawn = supervisor_spawn,
		.process_wait_poll = supervisor_wait_poll,
		.process_terminate = supervisor_terminate,
		.registry_provider_dead = supervisor_provider_dead,
		.service_reconcile = supervisor_service_reconcile,
		.registry_unenroll = supervisor_unenroll,
		.close_handle = supervisor_close,
		.orphan_reconcile = supervisor_orphan,
		.monotonic_now_ns = monotonic_now,
	};
	supervisor_runtime_config_t config = {
		.contract_identity = production_contract_identity,
		.slot_count = ZERO_PRODUCTION_DEVICE_ACCEPTANCE ? 2 : 1,
		.restart_budget = 2,
		.base_backoff_ns = 0,
		.maximum_backoff_ns = 0,
		.stable_after_ns = UINT64_MAX,
		.enrollment_identity_seed = PROVIDER_ENROLLMENT_SEED,
		.nonce_seed = PROVIDER_NONCE_SEED,
	};
	if(supervisor_runtime_init(&state->supervisor, &config, &ops, state)
			!= SUPERVISOR_RUNTIME_OK) fail(4);
	if(supervisor_runtime_start(&state->supervisor,
				PRODUCTION_SUPERVISOR_SLOT_PING,
				PROVIDER_SERVICE_COOKIE, &state->provider_token)
				!= SUPERVISOR_RUNTIME_OK) fail(4);
	supervisor_poll_until(state, PRODUCTION_SUPERVISOR_SLOT_PING,
		SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	wait_for_request(&state->provider);
	if(zero_experimental_registry_actor_process_one(&state->actor,
			state->provider.enrollment_identity) != 0
			|| supervisor_runtime_mark_published(&state->supervisor,
				state->provider_token) != SUPERVISOR_RUNTIME_OK) fail(5);
	(void)child_spawn(state, &state->client, ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_CLIENT,
		++state->next_client_identity, 1, 0, false);
	wait_for_request(&state->client);
	if(zero_experimental_registry_actor_process_one(&state->actor,
			state->client.enrollment_identity) != 0) fail(6);
	wait_for_request(&state->client);
	if(supervisor_runtime_fault(&state->supervisor, state->provider_token,
			SUPERVISOR_EXIT_REASON_TERMINATED) != SUPERVISOR_RUNTIME_OK)
		fail(7);
	supervisor_poll_until(state, PRODUCTION_SUPERVISOR_SLOT_PING,
		SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	wait_for_request(&state->provider);
	if(zero_experimental_registry_actor_process_one(&state->actor,
			state->provider.enrollment_identity) != 0
			|| !registry_provider_generation(state,
				state->provider.enrollment_identity, 2)) fail(8);
	(void)child_spawn(state, &state->new_client,
		ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_CLIENT_NEW, ++state->next_client_identity, 2, 0,
		false);
	wait_for_request(&state->new_client);
	if(zero_experimental_registry_actor_process_one(&state->actor,
			state->new_client.enrollment_identity) != 0) fail(9);
	production_child_finish(state, &state->new_client, CLIENT_AUDIT_COOKIE, 0x60);
	supervisor_runtime_token_t restart_token =
		supervisor_wait_restart_provider(state);
	supervisor_provider_dead_only(state);
	child_terminate(&state->client, 0x67);
	production_child_finish(state, &state->client, CLIENT_AUDIT_COOKIE, 0x68);
	supervisor_finish_restart_provider(state, restart_token);
	if(supervisor_runtime_start(&state->supervisor,
			PRODUCTION_SUPERVISOR_SLOT_PING,
			PROVIDER_SERVICE_COOKIE, &state->provider_token)
			!= SUPERVISOR_RUNTIME_OK) fail(0x79);
	supervisor_poll_until(state, PRODUCTION_SUPERVISOR_SLOT_PING,
		SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	wait_for_request(&state->provider);
	if(zero_experimental_registry_actor_process_one(&state->actor,
			state->provider.enrollment_identity) != 0
			|| !registry_provider_generation(state,
				state->provider.enrollment_identity, 3)
			|| supervisor_runtime_mark_published(&state->supervisor,
				state->provider_token) != SUPERVISOR_RUNTIME_OK) fail(0x7a);
	state->service_waitset = service_waitset_create(state);
	service_waitset_bind(state, PRODUCTION_SUPERVISOR_SLOT_PING,
		state->provider.request_receive, state->provider.spawn.process_handle);
	/* 启动完成的可观测事实是下面 fixture 的退出码，不是串口文本：
	 * 内核不再提供日志通道，init 也没有理由替内核向 console 写格式。 */
	REPORT_STAGE(state, "ready");
#if ZERO_ROOT_FIXTURE_EXIT_AFTER_READY
	process_exit(0);
#endif
	for(;;) {
		uint32_t progressed;
		if(zero_experimental_registry_actor_maintenance(&state->actor) != 0
				|| supervisor_runtime_poll(&state->supervisor, 1, &progressed)
					!= SUPERVISOR_RUNTIME_OK) fail(51);
		if(progressed == 0) {
			if(supervisor_has_active_spawn(state))
				(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
			else service_waitset_block(state);
		}
	}
}
