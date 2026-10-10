#include <service/experimental/registry_actor.h>
#include <service/experimental/supervisor_backend.h>
#include <zero/experimental/construction_syscall.h>
#include <zero/experimental/endpoint_syscall.h>
#include <zero/experimental/wait_syscall.h>
#include <service/experimental/spawn.h>
#include <service/experimental/spawn_runtime.h>
#include <zero/experimental/native_image.h>
#include <service/experimental/supervisor_runtime.h>
#include <service/experimental/registry_wire_codec.h>

#define CONTROL_VADDR 0x600000ULL
#define CONTROL_HANDLE 0x100000002ULL
#define DOMAIN_HANDLE 0x100000001ULL
#define CHILD_CODE_VADDR 0x400000ULL
#define CHILD_BOOTSTRAP_VADDR 0x500000ULL
#define CHILD_LOADER_STAGING_VADDR 0x710000ULL
#define CHILD_STACK_BASE 0x7fffffdfc000ULL
#define ACTOR_VADDR 0x800000ULL
#define ACTOR_PAGES 32ULL
#define DESCRIPTOR_BUILD_VADDR 0xa00000ULL
#define DESCRIPTOR_SCRATCH_BASE 0xb00000ULL
#define IMAGE_WIRE_VADDR 0xc00000ULL
#define BROKER_CHILD_ROLE_PROVIDER 0x101ULL
#define BROKER_CHILD_ROLE_CLIENT 0x102ULL
#define BROKER_CHILD_ROLE_ROLLBACK 0x103ULL

typedef struct child_bootstrap {
	uint64_t role;
	uint64_t endpoint;
} child_bootstrap_t;

typedef struct actor_channel actor_channel_t;

typedef struct phase4_context {
	zero_experimental_registry_actor_t *actor;
	zero_experimental_supervisor_backend_t supervisor_backend;
	const zero_experimental_native_image_t *image;
	const void *image_wire;
	size_t image_size;
	uint64_t now;
	uint64_t descriptor_token;
	uint32_t spawn_count;
	actor_channel_t *provider_channel;
	spawn_result_t *provider_spawn;
} phase4_context_t;

struct actor_channel {
	uint64_t request;
	uint64_t reply;
	uint64_t descriptor;
	uint64_t token;
	uint64_t identity;
	uintptr_t descriptor_scratch_address;
	size_t descriptor_size;
};

static_assert(CHILD_LOADER_STAGING_VADDR + ZERO_PAGE_SIZE <= ACTOR_VADDR);
static_assert(ACTOR_VADDR + ACTOR_PAGES * ZERO_PAGE_SIZE
	<= DESCRIPTOR_BUILD_VADDR);
static_assert(DESCRIPTOR_BUILD_VADDR + ZERO_PAGE_SIZE
	<= DESCRIPTOR_SCRATCH_BASE);
static_assert(DESCRIPTOR_SCRATCH_BASE
	+ ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS * ZERO_PAGE_SIZE
	<= IMAGE_WIRE_VADDR);

extern const uint8_t registry_broker_child_start[];
extern const uint8_t registry_broker_child_end[];

static volatile uint64_t *const control = (void *)CONTROL_VADDR;

static void trace(const char *message, size_t size) {
	(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)message, size,
		0, 0, 0, 0);
}

static void fail(uint64_t status) {
	control[0] = status;
	process_exit(status);
}

static uint64_t endpoint_create(uint64_t owner) {
	zero_experimental_endpoint_create_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
		.queue_depth = 4,
		.maximum_inline_bytes = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX,
		.maximum_queued_inline_bytes = 4 * ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX,
		.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.resource_domain = DOMAIN_HANDLE,
		.lifetime_owner_process = owner,
	};
	int64_t handle = zero_experimental_endpoint_create(&descriptor);
	if(handle < 0) fail(40);
	return (uint64_t)handle;
}

static void wait_process(uint64_t process, int64_t expected_status) {
	zero_experimental_wait_process_wait_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		.deadline_ns = UINT64_MAX,
	};
	if(zero_experimental_wait_process_wait(process, &descriptor) != 0
			|| descriptor.exit_record.status != expected_status)
		fail(41);
}

static spawn_result_t spawn_child(const zero_experimental_native_image_t *image,
		const void *wire, size_t wire_size, uint64_t audit_cookie,
		uint64_t role, bool accept_post_start_error) {
	child_bootstrap_t bootstrap = { .role = role };
	spawn_cap_install_t control_install = {
		.source_handle = CONTROL_HANDLE,
		.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE,
		.operation = SPAWN_CAP_DERIVE,
		.source = SPAWN_CAP_SOURCE_HANDLE,
	};
	zero_spawn_context_t context = {
		.resource_domain = DOMAIN_HANDLE,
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
	spawn_request_t request = {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = 1,
			.issuer_identity = 0x3201,
			.package_digest = { 0x71, 0x72, 0x73, 0x74 },
		},
		.image_bytes = wire,
		.image_size = wire_size,
		.image = image,
		.audit_cookie = audit_cookie,
		.stack_address = CHILD_STACK_BASE,
		.stack_size = ZERO_PAGE_SIZE,
		.stack_pointer = CHILD_STACK_BASE + ZERO_PAGE_SIZE - 16,
		.bootstrap_address = CHILD_BOOTSTRAP_VADDR,
		.bootstrap_bytes = &bootstrap,
		.bootstrap_size = sizeof(bootstrap),
		.cap_installs = &control_install,
		.cap_install_count = 1,
	};
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result = {0};
	spawn_status_t status = spawn_transaction_run(&transaction, &request,
		&zero_spawn_syscall_ops, &context, &result);
	if(status != SPAWN_OK
			&& !(accept_post_start_error && status == SPAWN_POST_START_ERROR))
		fail(42 + result.failure_stage);
	return result;
}

static int reject_thread_start(void *opaque, uint64_t thread) {
	(void)opaque;
	(void)thread;
	return -SYSCALL_EIO;
}

typedef struct rollback_verify_context {
	zero_spawn_context_t spawn;
	uint64_t branch;
} rollback_verify_context_t;

static int record_cap_install_prepare(void *opaque, uint64_t process,
		uint64_t thread, const spawn_cap_install_t *install,
		uint64_t *out_branch, uint64_t *out_child_handle) {
	rollback_verify_context_t *context = opaque;
	int error = zero_spawn_syscall_ops.cap_install_prepare(&context->spawn,
		process, thread, install, out_branch, out_child_handle);
	context->branch = *out_branch;
	return error;
}

static void verify_spawn_rollback(const zero_experimental_native_image_t *image,
		const void *wire, size_t wire_size) {
	child_bootstrap_t bootstrap = { .role = BROKER_CHILD_ROLE_ROLLBACK };
	rollback_verify_context_t context = { .spawn = {
		.resource_domain = DOMAIN_HANDLE,
		.process_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
			| CAP_RIGHT_DUPLICATE
			| CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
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
	} };
	spawn_cap_install_t install = {
		.source_handle = CONTROL_HANDLE,
		.rights = CAP_RIGHT_CLOSE,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.operation = SPAWN_CAP_DERIVE,
		.source = SPAWN_CAP_SOURCE_HANDLE,
		.expected_object_type = SPAWN_OBJECT_MEMORY,
	};
	spawn_request_t request = {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = 1,
			.issuer_identity = 0x3201,
			.package_digest = { 0x71, 0x72, 0x73, 0x74 },
		},
		.image_bytes = wire, .image_size = wire_size, .image = image,
		.audit_cookie = 0x3001, .stack_address = CHILD_STACK_BASE,
		.stack_size = ZERO_PAGE_SIZE,
		.stack_pointer = CHILD_STACK_BASE + ZERO_PAGE_SIZE - 16,
		.bootstrap_address = CHILD_BOOTSTRAP_VADDR,
		.bootstrap_bytes = &bootstrap, .bootstrap_size = sizeof(bootstrap),
		.cap_installs = &install, .cap_install_count = 1,
	};
	spawn_ops_t ops = zero_spawn_syscall_ops;
	ops.cap_install_prepare = record_cap_install_prepare;
	ops.thread_start = reject_thread_start;
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result = {0};
	spawn_status_t status = spawn_transaction_run(&transaction, &request,
		&ops, &context, &result);
	int64_t branch_close = context.branch == 0
		? 0 : zero_cap_close(context.branch);
	if(status != SPAWN_BACKEND_ERROR) fail(60);
	if(result.failure_stage != SPAWN_STAGE_START) fail(61);
	if(result.rollback_error != 0) fail(62);
	if(context.branch == 0) fail(63);
	if(branch_close != -SYSCALL_EBADF
			&& branch_close != -SYSCALL_EKEYREVOKED) fail(64);
	if(control[15] != 0) fail(65);
}

static registry_key_t registry_key(void) {
	registry_key_t key = { .name_length = 7, .name = "svc/p00" };
	key.interface_id[0] = 0x5a;
	key.interface_id[15] = 1;
	return key;
}

static actor_channel_t actor_enroll(phase4_context_t *context,
		uint64_t identity, uint64_t process, bool provider,
		const zero_experimental_contract_identity_t *contract_identity,
		const void *descriptor, size_t descriptor_size) {
	uintptr_t scratch = 0;
	for(size_t slot = 0; slot < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS; slot++) {
		uintptr_t candidate = DESCRIPTOR_SCRATCH_BASE + slot * ZERO_PAGE_SIZE;
		bool occupied = false;
		for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS; i++)
			if(context->actor->enrollments[i].occupied
					&& context->actor->enrollments[i].descriptor_scratch_address
						== candidate) occupied = true;
		if(!occupied) {
			scratch = candidate;
			break;
		}
	}
	if(scratch == 0) fail(72);
	actor_channel_t channel = {
		.request = endpoint_create(0),
		.reply = endpoint_create(0),
		.identity = identity,
		.token = ++context->descriptor_token,
		.descriptor_scratch_address = scratch,
		.descriptor_size = descriptor_size,
	};
	int64_t memory = zero_memory_create(ZERO_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
		CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE);
	if(memory < 0 || zero_memory_map((uint64_t)memory, DESCRIPTOR_BUILD_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		fail(70);
	memcpy((void *)DESCRIPTOR_BUILD_VADDR, descriptor, descriptor_size);
	if(zero_memory_protect((uint64_t)memory, MEMORY_PROT_READ) != 0
			|| zero_memory_seal((uint64_t)memory, 0, ZERO_PAGE_SIZE,
				MEMORY_SEAL_NO_WRITE) != 0
			|| zero_memory_unmap((uint64_t)memory) != 0)
		fail(71);
	channel.descriptor = (uint64_t)memory;
	zero_experimental_registry_actor_enrollment_t enrollment = {
		.contract_identity = *contract_identity,
		.identity = identity,
		.process_install_capability = process,
		.request_receive_endpoint = channel.request,
		.reply_send_endpoint = channel.reply,
		.descriptor_slice = channel.descriptor,
		.descriptor_token = channel.token,
		.descriptor_scratch_address = channel.descriptor_scratch_address,
		.descriptor_size = descriptor_size,
		.provider = provider,
	};
	if(zero_experimental_registry_actor_enroll(context->actor, &enrollment)
			!= REGISTRY_OK)
		fail(72);
	return channel;
}

static void actor_request(zero_experimental_registry_actor_t *actor,
		const actor_channel_t *channel, uint16_t opcode, uint64_t request_id,
		uint8_t reply[72]) {
	struct {
		zero_experimental_endpoint_send_descriptor_t descriptor;
		zero_experimental_registry_wire_v1_message_header_t message;
	} request = {0};
	request.descriptor.size = sizeof(request);
	request.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	request.descriptor.inline_length = sizeof(request.message);
	request.descriptor.inline_offset = sizeof(request.descriptor);
	request.message.magic = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC;
	request.message.version = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION;
	request.message.opcode = opcode;
	request.message.size = sizeof(request.message);
	request.message.request_id = request_id;
	request.message.descriptor_handle = channel->token;
	trace("phase4-user: request-send\n", 26);
	if(zero_experimental_endpoint_send(channel->request, &request.descriptor)
			!= 0)
		fail(73);
	zero_experimental_endpoint_inspect_descriptor_t inspect = {
		.size = sizeof(inspect),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
	};
	if(zero_experimental_endpoint_inspect(channel->request, &inspect) != 0
			|| inspect.queue_count != 1)
		fail(78);
	trace("phase4-user: actor-enter\n", 25);
	if(zero_experimental_registry_actor_process_one(actor, channel->identity) != 0)
		fail(73);
	trace("phase4-user: actor-return\n", 26);
	struct {
		zero_experimental_endpoint_receive_descriptor_t descriptor;
		uint8_t bytes[72];
	} response = {0};
	response.descriptor.size = sizeof(response);
	response.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	response.descriptor.flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT;
	response.descriptor.deadline_ns = UINT64_MAX;
	response.descriptor.inline_capacity = sizeof(response.bytes);
	response.descriptor.inline_offset = sizeof(response.descriptor);
	if(zero_experimental_endpoint_receive(channel->reply, &response.descriptor)
			!= 0
			|| response.descriptor.inline_length != 72)
		fail(74);
	trace("phase4-user: reply-recv\n", 24);
	memcpy(reply, response.bytes, 72);
}

static uint32_t reply_status(const uint8_t reply[72]) {
	uint32_t status;
	memcpy(&status, reply + 32, sizeof(status));
	return status;
}

static uint64_t reply_u64(const uint8_t reply[72], size_t offset) {
	uint64_t value;
	memcpy(&value, reply + offset, sizeof(value));
	return value;
}

static int supervisor_spawn(void *opaque,
		const supervisor_runtime_spawn_request_t *request,
		supervisor_runtime_spawn_result_t *out_result) {
	phase4_context_t *context = opaque;
	uint64_t audit = context->spawn_count++ == 0 ? 0x1001 : 0x1002;
	*context->provider_spawn = spawn_child(context->image, context->image_wire,
		context->image_size, audit, BROKER_CHILD_ROLE_PROVIDER, true);
	out_result->process_handle = context->provider_spawn->process_handle;
	out_result->process_identity = context->provider_spawn->process_identity;
	out_result->contract_identity = request->contract_identity;
	out_result->contract_identity.target_process_identity =
		out_result->process_identity;
	out_result->started = context->provider_spawn->started;
	out_result->handle_count = context->provider_spawn->cleanup_handle_count;
	memcpy(out_result->handles, context->provider_spawn->cleanup_handles,
		out_result->handle_count * sizeof(out_result->handles[0]));
	if(context->provider_spawn->post_start_failure)
		return context->provider_spawn->operation_error != 0
			? context->provider_spawn->operation_error : -SYSCALL_EIO;
	registry_key_t key = registry_key();
	uint8_t descriptor[sizeof(zero_experimental_registry_wire_v1_publish_descriptor_t)] = {0};
	size_t descriptor_size = 0;
	if(zero_experimental_registry_wire_v1_serialize_publish_descriptor(&key, 1,
			request->listener_plan.generation == 1 ? 0 : 1, NULL, 0,
			4, 64, 256, request->instance_nonce,
			request->listener_plan.previous_generation, descriptor,
			sizeof(descriptor), &descriptor_size) != REGISTRY_OK)
		return -SYSCALL_EINVAL;
	*context->provider_channel = actor_enroll(context,
		request->enrollment_identity, context->provider_spawn->process_handle,
		true, &out_result->contract_identity, descriptor, descriptor_size);
	control[context->spawn_count == 1 ? 11 : 12] =
		context->provider_channel->descriptor_scratch_address;
	return SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static int supervisor_terminate(void *opaque, uint64_t process) {
	(void)opaque;
	return (int)zero_experimental_construction_process_terminate(process, 66);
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

static int supervisor_wait_poll(void *opaque, uint64_t process,
		supervisor_runtime_token_t token,
		uint64_t wait_generation,
		supervisor_exit_record_t *out_record) {
	phase4_context_t *context = opaque;
	return zero_experimental_supervisor_process_wait_poll(
		&context->supervisor_backend,
		process, token, wait_generation, out_record);
}

static int supervisor_provider_dead(void *opaque, uint64_t identity,
		uint32_t reason) {
	phase4_context_t *context = opaque;
	if(zero_experimental_registry_actor_maintenance(context->actor) != 0)
		return -SYSCALL_EIO;
	return zero_experimental_registry_actor_provider_dead(context->actor, identity,
		(uint16_t)reason) == REGISTRY_OK ? 0 : -SYSCALL_EIO;
}

static int supervisor_unenroll(void *opaque, uint64_t identity) {
	phase4_context_t *context = opaque;
	if(zero_experimental_registry_actor_maintenance(context->actor) != 0)
		return -SYSCALL_EIO;
	return zero_experimental_registry_actor_unenroll(context->actor, identity)
		== REGISTRY_OK ? 0 : -SYSCALL_EIO;
}

static int supervisor_close(void *opaque, uint64_t handle) {
	(void)opaque;
	return (int)zero_cap_close(handle);
}

static uint64_t supervisor_now(void *opaque) {
	phase4_context_t *context = opaque;
	return ++context->now;
}

static void supervisor_until(supervisor_runtime_t *runtime,
		supervisor_runtime_state_t state, uint32_t incarnation) {
	for(uint32_t i = 0; i < 100000; i++) {
		uint32_t progressed;
		if(supervisor_runtime_poll(runtime, 1, &progressed)
				!= SUPERVISOR_RUNTIME_OK)
			fail(76);
		if(runtime->slots[0].state == state
				&& runtime->slots[0].incarnation == incarnation)
			return;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	fail(77);
}

__attribute__((noreturn)) void registry_broker_main(void) {
	const size_t child_size = registry_broker_child_end
		- registry_broker_child_start;
	int64_t wire_memory = zero_memory_create(ZERO_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0);
	if(wire_memory < 0 || zero_memory_map((uint64_t)wire_memory,
			IMAGE_WIRE_VADDR, MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		fail(2);
	uint8_t *wire = (void *)IMAGE_WIRE_VADDR;
	memset(wire, 0, ZERO_PAGE_SIZE);
	const size_t data_offset = ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE
		+ ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE;
	if(child_size == 0 || data_offset + child_size > ZERO_PAGE_SIZE) fail(2);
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
	memcpy(wire + data_offset, registry_broker_child_start, child_size);
	zero_experimental_native_image_t image;
	const zero_experimental_native_image_policy_t policy = {
		.virtual_address_min = ZERO_USER_VADDR_MIN,
		.virtual_address_max = ZERO_USER_VADDR_MAX,
		.page_size = ZERO_PAGE_SIZE,
	};
	if(zero_experimental_native_image_parse_wire_v1(wire,
			data_offset + child_size, &policy, &image)
			!= ZERO_EXPERIMENTAL_NATIVE_IMAGE_OK) fail(3);
	verify_spawn_rollback(&image, wire, data_offset + child_size);
	trace("phase4-user: rollback\n", 22);

	int64_t arena = zero_memory_create(ACTOR_PAGES * ZERO_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0);
	if(arena < 0 || zero_memory_map((uint64_t)arena, ACTOR_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		fail(4);
	zero_experimental_registry_actor_t *actor = (void *)ACTOR_VADDR;
	static_assert(sizeof(*actor) <= ACTOR_PAGES * ZERO_PAGE_SIZE);
	zero_experimental_registry_actor_init(actor, 0x44, DOMAIN_HANDLE);
	actor_channel_t provider_channel = {0};
	spawn_result_t provider_spawn = {0};
	phase4_context_t context = {
		.actor = actor, .image = &image, .image_wire = wire,
		.image_size = data_offset + child_size, .now = 100,
		.descriptor_token = 0x500,
		.provider_channel = &provider_channel,
		.provider_spawn = &provider_spawn,
	};

	spawn_result_t client = spawn_child(&image, wire,
		data_offset + child_size, 0x2001, BROKER_CHILD_ROLE_CLIENT, false);
	registry_key_t key = registry_key();
	uint8_t connect_descriptor[sizeof(zero_experimental_registry_wire_v1_connect_descriptor_t)] = {0};
	size_t connect_size = 0;
	if(zero_experimental_registry_wire_v1_serialize_connect_descriptor(&key, 1, 0, NULL, 0,
			ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | CAP_RIGHT_CLOSE, 0, 1,
			connect_descriptor, sizeof(connect_descriptor), &connect_size)
			!= REGISTRY_OK)
		fail(5);
	actor_channel_t client_channel = actor_enroll(&context,
		client.process_identity, client.process_handle, false,
		&client.contract_identity,
		connect_descriptor, connect_size);
	control[13] = client_channel.descriptor_scratch_address;

	zero_experimental_supervisor_backend_init(&context.supervisor_backend, NULL,
		NULL);
	supervisor_runtime_ops_t supervisor_ops = {
		.spawn = supervisor_spawn,
		.process_wait_poll = supervisor_wait_poll,
		.process_terminate = supervisor_terminate,
		.registry_provider_dead = supervisor_provider_dead,
		.registry_unenroll = supervisor_unenroll,
		.close_handle = supervisor_close,
		.orphan_reconcile = supervisor_orphan,
		.monotonic_now_ns = supervisor_now,
	};
	supervisor_runtime_config_t supervisor_config = {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = 1,
			.issuer_identity = 0x3201,
			.package_digest = { 0x71, 0x72, 0x73, 0x74 },
		},
		.slot_count = 1, .restart_budget = 2, .base_backoff_ns = 1,
		.maximum_backoff_ns = 4, .stable_after_ns = 1000,
		.enrollment_identity_seed = 0x600, .nonce_seed = 0x700,
	};
	uintptr_t runtime_address = (ACTOR_VADDR + sizeof(*actor) + 15) & ~15ULL;
	static_assert(sizeof(*actor) + sizeof(supervisor_runtime_t) + 15
		<= ACTOR_PAGES * ZERO_PAGE_SIZE);
	supervisor_runtime_t *runtime = (void *)runtime_address;
	if(supervisor_runtime_init(runtime, &supervisor_config, &supervisor_ops,
			&context) != SUPERVISOR_RUNTIME_OK
			|| supervisor_runtime_start(runtime, 0, 0x9001, NULL)
				!= SUPERVISOR_RUNTIME_OK)
		fail(6);
	supervisor_until(runtime, SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED, 1);
	trace("phase4-user: spawned-1\n", 23);

	uint8_t reply[72];
	actor_request(actor, &provider_channel, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH, 0x1001,
		reply);
	if(reply_status(reply) != REGISTRY_OK || reply_u64(reply, 40) != 1)
		fail(7);
	trace("phase4-user: published-1\n", 25);
	uint64_t old_listener = actor->core.publications[0].listener;
	uint64_t old_lease = actor->core.publications[0].lease;
	control[5] = reply_u64(reply, 56);
	control[1] = old_listener;
	control[2] = old_lease;
	control[0] = 2;
	while(control[61] != 1)
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	if(supervisor_runtime_mark_published(runtime,
			(supervisor_runtime_token_t) { .slot = 0, .incarnation = 1 })
			!= SUPERVISOR_RUNTIME_OK)
		fail(8);
	actor_request(actor, &client_channel, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT, 0x2001, reply);
	if(reply_status(reply) != REGISTRY_OK || reply_u64(reply, 48) != 1)
		fail(9);
	trace("phase4-user: connected\n", 23);
	control[4] = reply_u64(reply, 40);
	wait_process(client.process_handle, 0);
	trace("phase4-user: client-dead\n", 25);
	/* Provider reply handles are local to one child capability table. */
	control[5] = 0;
	supervisor_until(runtime, SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED, 2);
	trace("phase4-user: spawned-2\n", 23);
	if(actor->core.publications[0].state != REGISTRY_PUBLICATION_FREE)
		fail(10);

	actor_request(actor, &provider_channel, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH, 0x1002,
		reply);
	if(reply_status(reply) != REGISTRY_OK || reply_u64(reply, 40) != 2)
		fail(11);
	trace("phase4-user: published-2\n", 25);
	uint64_t new_listener = actor->core.publications[0].listener;
	uint64_t new_lease = actor->core.publications[0].lease;
	if(new_listener == old_listener) fail(12);
	control[3] = new_listener;
	control[6] = new_lease;
	control[10] = endpoint_create(0);
	control[0] = 3;
	while(control[62] != 1)
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	if(supervisor_runtime_mark_published(runtime,
			(supervisor_runtime_token_t) { .slot = 0, .incarnation = 2 })
			!= SUPERVISOR_RUNTIME_OK
			|| supervisor_runtime_fault(runtime,
				(supervisor_runtime_token_t) { .slot = 0, .incarnation = 2 }, 2)
				!= SUPERVISOR_RUNTIME_OK)
		fail(13);
	supervisor_until(runtime, SUPERVISOR_RUNTIME_BACKOFF, 2);
	trace("phase4-user: reconciled-2\n", 26);
	if(zero_experimental_registry_actor_unenroll(actor, client.process_identity)
			!= REGISTRY_OK)
		fail(14);
	(void)zero_cap_close(client.process_handle);
	control[7] = 2;
	control[8] = context.spawn_count;
	control[9] = 1;
	control[0] = 1;
	while(control[63] != 1)
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	process_exit(0);
}
