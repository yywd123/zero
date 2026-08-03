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
#include <service/experimental/device_claim_spawn.h>
#include <service/experimental/serial.h>
#include <zero/experimental/native_image.h>
#include <service/experimental/supervisor_runtime.h>
#include <service/experimental/registry_wire_codec.h>

#define CHILD_CODE_VADDR 0x0000000000400000ULL
#define CHILD_BOOTSTRAP_VADDR 0x0000000000500000ULL
#define CHILD_DESCRIPTOR_VADDR 0x0000000000600000ULL
#define CHILD_LOADER_STAGING_VADDR 0x0000000000610000ULL
#define CHILD_STACK_BASE 0x00007fffffdfc000ULL
#define REGISTRY_ARENA_VADDR 0x0000000000700000ULL
#define REGISTRY_ARENA_PAGES 32ULL
#define COM2_SERVICE_VADDR \
	(REGISTRY_ARENA_VADDR + (REGISTRY_ARENA_PAGES - 1) * ZERO_PAGE_SIZE)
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
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
#define DEVICE_CHILD_CODE_VADDR 0x0000000000900000ULL
#define DEVICE_CHILD_BOOTSTRAP_VADDR 0x0000000000910000ULL
#define DEVICE_CHILD_STATUS_VADDR 0x0000000000920000ULL
#define DEVICE_MANAGER_STATUS_VADDR 0x0000000000930000ULL
#define DEVICE_VGA_MANAGER_STATUS_VADDR 0x0000000000940000ULL
#define DEVICE_CHILD_STACK_BASE 0x00007fffffdfa000ULL
#define DEVICE_PROPOSAL_TTL_NS 2000000000ULL
#define DEVICE_WAIT_NS 3000000000ULL
#define DEVICE_BOOTSTRAP_MAGIC 0x5a444556U
#define DEVICE_STATUS_MAGIC 0x5a445253U
#define DEVICE_BOOTSTRAP_COM2 1U
#define DEVICE_BOOTSTRAP_VGA 2U
#define DEVICE_DRIVER_READY 1U
#define DEVICE_DRIVER_READY_ACCEPTED 1U
#define DEVICE_COM2_AUDIT_COOKIE 0x455850434f4d3201ULL
#define DEVICE_VGA_AUDIT_COOKIE 0x4558505647410001ULL
#define DEVICE_READY_NONCE_SALT UINT64_C(0x52454144594e4f4e)
#define DEVICE_COM2_REQUEST_IDENTITY_LOW UINT64_C(0x50524f44434f4d32)
#define DEVICE_COM2_REQUEST_IDENTITY_HIGH_SALT UINT64_C(0xc33ca55a5aa5c33c)
#define DEVICE_COM2_CONTROL_INSTALL_TAG UINT64_C(0x434f4d32434f4e54)
#define DEVICE_COM2_BUNDLE_INSTALL_TAG UINT64_C(0x434f4d3242554e44)
#define DEVICE_COM2_PIO_INSTALL_TAG UINT64_C(0x434f4d3250494f31)
#define DEVICE_COM2_IRQ_INSTALL_TAG UINT64_C(0x434f4d3249525133)
#define DEVICE_VGA_REQUEST_IDENTITY_LOW UINT64_C(0x50524f4456474101)
#define DEVICE_VGA_REQUEST_IDENTITY_HIGH_SALT UINT64_C(0xa55a5aa5c33cc33c)
#define DEVICE_VGA_CONTROL_INSTALL_TAG UINT64_C(0x564741434f4e5452)
#define DEVICE_VGA_BUNDLE_INSTALL_TAG UINT64_C(0x56474142554e444c)
#define DEVICE_VGA_MMIO_INSTALL_TAG UINT64_C(0x5647414d4d494f31)
#define COM2_RESTART_BUDGET 8U
#define COM2_BASE_BACKOFF_NS UINT64_C(1000000)
#define COM2_MAXIMUM_BACKOFF_NS UINT64_C(100000000)
#define COM2_STABLE_AFTER_NS UINT64_C(1000000000)
#define PRODUCTION_ADAPTER_INJECT_COM2_PRE_START BIT(0)
#define PRODUCTION_ADAPTER_INJECT_COM2_POST_START BIT(1)
#define PRODUCTION_ADAPTER_INJECT_VGA_POST_START BIT(2)
#define PRODUCTION_ADAPTER_INJECT_COM2_MASK \
	(PRODUCTION_ADAPTER_INJECT_COM2_PRE_START \
		| PRODUCTION_ADAPTER_INJECT_COM2_POST_START)
#endif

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

#if ZERO_PRODUCTION_Q35_ACCEPTANCE
typedef struct production_com2_service production_com2_service_t;
static bool production_com2_provider_dead_complete(production_state_t *state,
	uint64_t identity);
static int production_com2_unenroll(production_state_t *state,
	uint64_t identity, bool actor_done);
#endif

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
	uint64_t root_resource_domain;
	uint64_t boot_timestamp_ns;
	uint64_t next_client_identity;
	uint64_t next_descriptor_token;
	uint64_t provider_dead_cleanup_identity;
	uint64_t unenroll_cleanup_identity;
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
	uint64_t device_catalog;
	uint64_t com2_registry_generation;
	production_com2_service_t *com2_service;
	production_child_t com2_stale_client;
	uint32_t adapter_inject_hits;
#endif
	uint64_t service_waitset;
	bool provider_spawned;
};

extern const uint8_t production_registry_child_start[];
extern const uint8_t production_registry_child_end[];

#if ZERO_PRODUCTION_Q35_ACCEPTANCE
typedef struct device_child_bootstrap {
	uint32_t magic;
	uint16_t version;
	uint16_t kind;
	uint32_t size;
	uint32_t reserved0;
	uint64_t bundle;
	uint64_t pio;
	uint64_t irq;
	uint64_t mmio;
	uint64_t deadline_ns;
	uint64_t process_identity;
	uint64_t audit_cookie;
	uint64_t ready_nonce;
	uint64_t generation;
	uint64_t reserved1;
	uint64_t registry_request_send;
	uint64_t registry_reply_receive;
	uint64_t registry_descriptor_token;
	uint64_t registry_expected_generation;
} device_child_bootstrap_t;

typedef struct device_driver_status {
	uint32_t magic;
	uint16_t version;
	uint16_t kind;
	uint32_t size;
	uint32_t state;
	uint64_t process_identity;
	uint64_t audit_cookie;
	uint64_t ready_nonce;
	uint64_t generation;
	uint64_t error;
	uint64_t shutdown;
} device_driver_status_t;

typedef struct production_device_view {
	uint64_t handle;
	zero_experimental_device_summary_record_t summary;
	zero_experimental_device_view_resource_record_t resources[2];
	zero_experimental_device_pio_detail_record_t pio;
	zero_experimental_device_irq_detail_record_t irq;
	zero_experimental_device_mmio_detail_record_t mmio;
	bool com2_property;
	bool vga_vendor;
	bool vga_device;
} production_device_view_t;

typedef struct production_device_child {
	uint64_t process;
	uint64_t thread;
	uint64_t process_identity;
	uint64_t code_memory;
	uint64_t stack_memory;
	uint64_t bootstrap_memory;
	uint64_t status_memory;
	uint64_t receipt;
	uint64_t control;
	uint64_t audit_cookie;
	uint64_t ready_nonce;
	uint64_t generation;
	uint64_t request_receive;
	uint64_t reply_send;
	uint64_t descriptor_slice;
	uint64_t descriptor_memory;
	uint64_t descriptor_token;
	uint64_t enrollment_identity;
	uintptr_t descriptor_scratch_address;
} production_device_child_t;

extern const uint8_t production_experimental_com2_child_start[];
extern const uint8_t production_experimental_com2_child_end[];
extern const uint8_t production_experimental_vga_child_start[];
extern const uint8_t production_experimental_vga_child_end[];

static int production_com2_spawn(production_state_t *state,
	const supervisor_runtime_spawn_request_t *runtime_request,
	supervisor_runtime_spawn_result_t *out_result);
static int production_com2_reconcile(production_state_t *state,
	const supervisor_runtime_reconcile_request_t *request);
static int production_com2_process_request(production_state_t *state,
	uint32_t incarnation);

static_assert(sizeof(device_child_bootstrap_t) == 128);
static_assert(sizeof(device_driver_status_t) == 64);
#endif

static_assert(sizeof(production_state_t)
	<= (REGISTRY_ARENA_PAGES - 1) * ZERO_PAGE_SIZE);
static_assert(REGISTRY_ARENA_VADDR + REGISTRY_ARENA_PAGES * ZERO_PAGE_SIZE
	<= ACTOR_DESCRIPTOR_BUILD);
static_assert(ACTOR_DESCRIPTOR_BUILD + ZERO_PAGE_SIZE
	<= ACTOR_DESCRIPTOR_SCRATCH_BASE);

static bool actor_cleanup_pending(const zero_experimental_registry_actor_t *actor);

static __attribute__((noreturn)) void fail(uint64_t status) {
	char message[] = "zero: production init fail 00\n";
	static const char digits[] = "0123456789abcdef";
	message[27] = digits[(status >> 4) & 15];
	message[28] = digits[status & 15];
	(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)message,
		sizeof(message) - 1, 0, 0, 0, 0);
	process_exit(status);
}

static bool bootstrap_valid(
		const zero_experimental_construction_production_bootstrap_t *block,
		size_t size) {
	if(!block || ((uintptr_t)block & 7)
			|| size
				!= ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE)
		return false;
	if(block->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
			|| block->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
			|| block->flags != 0
			|| block->size
				!= ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE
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
	zero_experimental_endpoint_create_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
		.queue_depth = 1,
		.maximum_inline_bytes = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX,
		.maximum_queued_inline_bytes = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX,
		.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.resource_domain = state->root_resource_domain,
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
		.resource_domain = state->root_resource_domain,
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
		.version = 1,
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
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
		return production_com2_spawn(state, request, out_result);
#else
		return -SYSCALL_ENOTSUP;
#endif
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
				|| error == -SYSCALL_ESRCH || error == -SYSCALL_EPIPE
				|| error == -SYSCALL_EKEYREVOKED;
		}
		zero_experimental_wait_process_wait_descriptor_t wait = {
			.size = sizeof(wait),
			.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
			.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK,
			.deadline_ns = 0,
		};
		int error = (int)zero_experimental_wait_process_wait(
			result->process_handle, &wait);
		if(error == 0 || error == -SYSCALL_ESRCH || error == -SYSCALL_EPIPE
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
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
	if(production_com2_provider_dead_complete(state, identity))
		return 0;
#endif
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
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
	int com2_result = production_com2_unenroll(state, identity, false);
	if(com2_result != -SYSCALL_ENOENT) return com2_result;
#endif
	if(zero_experimental_registry_actor_maintenance(&state->actor) != 0)
		return -SYSCALL_EIO;
	if(state->unenroll_cleanup_identity != 0) {
		if(state->unenroll_cleanup_identity != identity) return -SYSCALL_EBUSY;
		if(actor_cleanup_pending(&state->actor)) return -SYSCALL_EAGAIN;
		state->unenroll_cleanup_identity = 0;
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
		com2_result = production_com2_unenroll(state, identity, true);
		if(com2_result != -SYSCALL_ENOENT && com2_result != 0)
			return com2_result;
#endif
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
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
	com2_result = production_com2_unenroll(state, identity, true);
	if(com2_result != -SYSCALL_ENOENT && com2_result != 0)
		return com2_result;
#endif
	return 0;
}

static int supervisor_service_reconcile(void *opaque,
		const supervisor_runtime_reconcile_request_t *request) {
	production_state_t *state = opaque;
	(void)state;
	if(request->token.slot == PRODUCTION_SUPERVISOR_SLOT_PING
			&& request->service_cookie == PROVIDER_SERVICE_COOKIE)
		return SUPERVISOR_RUNTIME_OP_COMPLETE;
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
	if(request->token.slot == PRODUCTION_SUPERVISOR_SLOT_COM2
			&& request->service_cookie == COM2_SERVICE_COOKIE)
		return production_com2_reconcile(state, request);
#endif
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
		.capacity = ZERO_PRODUCTION_Q35_ACCEPTANCE ? 4 : 2,
		.rights = ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL
			| ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT | CAP_RIGHT_CLOSE,
		.resource_domain = state->root_resource_domain,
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

#if ZERO_PRODUCTION_Q35_ACCEPTANCE
static int service_waitset_unbind(production_state_t *state, uint32_t slot,
		bool *endpoint_bound, bool *process_bound) {
	if(*endpoint_bound) {
		int error = (int)zero_experimental_wait_waitset_delete(
			state->service_waitset, service_waitset_registration(slot,
				PRODUCTION_WAITSET_ENDPOINT_KIND));
		if(error != 0) return error;
		*endpoint_bound = false;
	}
	if(*process_bound) {
		int error = (int)zero_experimental_wait_waitset_delete(
			state->service_waitset, service_waitset_registration(slot,
				PRODUCTION_WAITSET_PROCESS_KIND));
		if(error != 0) return error;
		*process_bound = false;
	}
	return 0;
}
#endif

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
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
			int ret = production_com2_process_request(state,
				state->supervisor.slots[slot].incarnation);
			if(ret != 0 && ret != -EAGAIN) fail(55);
#else
			fail(56);
#endif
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
	if(result != 0 && result != -SYSCALL_EALREADY && result != -SYSCALL_ESRCH
			&& result != -SYSCALL_EPIPE && result != -SYSCALL_EKEYREVOKED)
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
	((uint32_t *)record)[8] = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX;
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

#if ZERO_PRODUCTION_Q35_ACCEPTANCE
static uint64_t device_now(uint64_t failure) {
	int64_t now = zero_syscall6(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0, 0);
	if(now < 0) fail(failure);
	return (uint64_t)now;
}

static void device_close(uint64_t *handle, uint64_t failure) {
	if(*handle == 0) return;
	if(zero_cap_close(*handle) != 0) fail(failure);
	*handle = 0;
}

static bool device_identity_equal(zero_experimental_device_identity_t a,
		zero_experimental_device_identity_t b) {
	return a.low == b.low && a.high == b.high;
}

static void device_view_read(uint64_t view, production_device_view_t *out) {
	memset(out, 0, sizeof(*out));
	out->handle = view;
	uint32_t cursor = 0;
	uint16_t resource_count = 0;
	for(;;) {
		alignas(8) uint8_t record[sizeof(
			zero_experimental_device_view_resource_record_t)];
		int64_t span = zero_experimental_device_view_describe(view, cursor,
			record, sizeof(record), 0);
		if(span == 0) break;
		if(span < (int64_t)sizeof(zero_experimental_device_record_header_t)
				|| span > (int64_t)sizeof(record) || (span & 7)) fail(0xd3);
		const zero_experimental_device_record_header_t *header
			= (const void *)record;
		if(header->size < sizeof(*header) || header->size > (uint32_t)span)
			fail(0xd4);
		switch(header->type) {
			case ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY:
				if(header->size != sizeof(out->summary)
						|| out->summary.header.size != 0) fail(0xd5);
				memcpy(&out->summary, record, sizeof(out->summary));
				break;
			case ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_PROPERTY: {
				if(header->size
						< offsetof(zero_experimental_device_property_u32_record_t,
							stream_padding)) fail(0xd6);
				const zero_experimental_device_property_u32_record_t *property
					= (const void *)record;
				if(property->value_type
						!= ZERO_EXPERIMENTAL_DEVICE_PROPERTY_VALUE_U32
						|| property->value_length != sizeof(uint32_t)) fail(0xd7);
				if(property->namespace_id
						== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM
						&& property->key
							== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE
						&& property->value
							== ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2)
					out->com2_property = true;
				if(property->namespace_id
						== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI
						&& property->key
							== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID
						&& property->value == 0x1234) out->vga_vendor = true;
				if(property->namespace_id
						== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI
						&& property->key
							== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID
						&& property->value == 0x1111) out->vga_device = true;
				break;
			}
			case ZERO_EXPERIMENTAL_DEVICE_RECORD_VIEW_RESOURCE:
				if(header->size != sizeof(out->resources[0])
						|| resource_count == 2) fail(0xd8);
				memcpy(&out->resources[resource_count++], record,
					sizeof(out->resources[0]));
				break;
			case ZERO_EXPERIMENTAL_DEVICE_RECORD_MMIO_DETAIL:
				if(header->size != sizeof(out->mmio)
						|| !(header->flags
							& ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL))
					fail(0xd9);
				memcpy(&out->mmio, record, sizeof(out->mmio));
				break;
			case ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL:
				if(header->size != sizeof(out->pio)
						|| !(header->flags
							& ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL))
					fail(0xd9);
				memcpy(&out->pio, record, sizeof(out->pio));
				break;
			case ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL:
				if(header->size != sizeof(out->irq)
						|| !(header->flags
							& ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL))
					fail(0xd9);
				memcpy(&out->irq, record, sizeof(out->irq));
				break;
			default:
				if(header->flags & ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL)
					fail(0xda);
		}
		if(UINT32_MAX - cursor < (uint32_t)span) fail(0xdb);
		cursor += (uint32_t)span;
	}
	if(out->summary.header.size != sizeof(out->summary)
			|| resource_count != out->summary.resource_count) fail(0xdc);
}

static bool device_view_is_vga(const production_device_view_t *view) {
	zero_experimental_device_identity_t expected = {
		.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW,
		.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH,
	};
	return device_identity_equal(view->summary.class_identity, expected)
		&& (view->summary.flags & (ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
			| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE))
			== (ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
				| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE)
		&& view->summary.resource_count == 1 && view->vga_vendor
		&& view->vga_device
		&& view->resources[0].resource_type
			== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO
		&& view->resources[0].resource_key == view->mmio.resource_key
		&& view->resources[0].operation_rights
			== ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP
		&& view->resources[0].logical_length == ZERO_PAGE_SIZE
		&& view->resources[0].minimum_granularity == ZERO_PAGE_SIZE
		&& view->resources[0].policy0 == ZERO_PAGE_SIZE
		&& view->resources[0].policy1
			== ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC
		&& view->mmio.length == ZERO_PAGE_SIZE
		&& view->mmio.page_granularity == ZERO_PAGE_SIZE
		&& view->mmio.cache_policy == ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC
		&& (view->mmio.physical_base & (ZERO_PAGE_SIZE - 1)) == 0;
}

static bool device_view_is_com2(const production_device_view_t *view) {
	zero_experimental_device_identity_t expected = {
		.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW,
		.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH,
	};
	const zero_experimental_device_view_resource_record_t *pio = NULL;
	const zero_experimental_device_view_resource_record_t *irq = NULL;
	for(uint16_t i = 0; i < view->summary.resource_count; i++) {
		if(view->resources[i].resource_type
				== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO) pio = &view->resources[i];
		else if(view->resources[i].resource_type
				== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ) irq = &view->resources[i];
	}
	return device_identity_equal(view->summary.class_identity, expected)
		&& (view->summary.flags & (ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
			| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE))
			== (ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
				| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE)
		&& view->com2_property && view->summary.resource_count == 2
		&& pio && irq && pio->resource_key == view->pio.resource_key
		&& pio->operation_rights == ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK
		&& pio->logical_length == 8 && pio->minimum_granularity == 1
		&& pio->policy0 == ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK
		&& pio->policy1 == 0 && view->pio.base == 0x2f8
		&& view->pio.length == 8
		&& view->pio.width_mask == ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK
		&& irq->resource_key == view->irq.resource_key
		&& irq->operation_rights == ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK
		&& irq->logical_length == 1 && irq->minimum_granularity == 1
		&& irq->policy0 == ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE
		&& irq->policy1 == 0
		&& view->irq.route_kind == ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI
		&& view->irq.source == 3
		&& view->irq.trigger == ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL
		&& view->irq.polarity == ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH;
}

static production_device_view_t device_find_com2(uint64_t catalog) {
	int64_t scan_result = zero_experimental_device_catalog_scan(catalog);
	if(scan_result < 0) fail(0x120);
	uint64_t scan = (uint64_t)scan_result;
	production_device_view_t found = {0};
	for(;;) {
		zero_experimental_device_scan_next_descriptor_t next = {
			.size = sizeof(next),
			.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		};
		int64_t result = zero_experimental_device_scan_next(scan, &next);
		if(result == ZERO_EXPERIMENTAL_DEVICE_SCAN_END) break;
		if(result != ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM || next.view_handle == 0)
			fail(0x121);
		production_device_view_t candidate;
		device_view_read(next.view_handle, &candidate);
		if(device_view_is_com2(&candidate)) {
			if(found.handle != 0) fail(0x122);
			found = candidate;
		} else {
			uint64_t handle = next.view_handle;
			device_close(&handle, 0x123);
		}
	}
	device_close(&scan, 0x125);
	if(found.handle == 0 || zero_experimental_device_view_revalidate(found.handle)
			!= 0) fail(0x126);
	return found;
}

static production_device_view_t device_find_vga(uint64_t catalog) {
	int64_t scan_result = zero_experimental_device_catalog_scan(catalog);
	if(scan_result < 0) fail(0xdd);
	uint64_t scan = (uint64_t)scan_result;
	production_device_view_t found = {0};
	for(;;) {
		zero_experimental_device_scan_next_descriptor_t next = {
			.size = sizeof(next),
			.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		};
		int64_t result = zero_experimental_device_scan_next(scan, &next);
		if(result == ZERO_EXPERIMENTAL_DEVICE_SCAN_END) break;
		if(result != ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM || next.view_handle == 0)
			fail(0xde);
		production_device_view_t candidate;
		device_view_read(next.view_handle, &candidate);
		if(device_view_is_vga(&candidate)) {
			if(found.handle != 0) fail(0xdf);
			found = candidate;
		} else {
			uint64_t handle = next.view_handle;
			device_close(&handle, 0xe0);
		}
	}
	device_close(&scan, 0xe2);
	if(found.handle == 0 || zero_experimental_device_view_revalidate(found.handle)
			!= 0) fail(0xe3);
	return found;
}

typedef struct device_vga_profile {
	zero_experimental_device_profile_header_record_t header;
	zero_experimental_device_profile_resource_request_record_t resource;
} device_vga_profile_t;

typedef struct device_com2_profile {
	zero_experimental_device_profile_header_record_t header;
	zero_experimental_device_profile_resource_request_record_t resources[2];
} device_com2_profile_t;

typedef struct device_com2_spawn_context {
	zero_spawn_context_t spawn;
	production_state_t *state;
	const production_device_view_t *view;
	production_device_child_t *child;
	uint64_t generation;
	device_claim_spawn_state_t claim;
} device_com2_spawn_context_t;

typedef struct device_vga_spawn_context {
	zero_spawn_context_t spawn;
	production_state_t *state;
	const production_device_view_t *view;
	device_claim_spawn_state_t claim;
} device_vga_spawn_context_t;

struct production_com2_service {
	production_device_view_t view;
	production_device_child_t child;
	device_com2_spawn_context_t context;
	zero_experimental_native_image_t spawn_image;
	device_child_bootstrap_t spawn_bootstrap;
	spawn_cap_install_t spawn_installs[2];
	spawn_request_t spawn_request;
	spawn_transaction_t spawn_transaction;
	spawn_result_t spawn_result;
	supervisor_runtime_token_t token;
	int pending_error;
	uint8_t registry_cleanup_stage;
	bool enrolled;
	bool endpoint_bound;
	bool process_bound;
	bool ready_accepted;
	bool spawn_initialized;
	bool spawn_finalized;
	bool service_reconciled;
};

static_assert(sizeof(production_com2_service_t) <= ZERO_PAGE_SIZE);

static bool production_com2_provider_dead_complete(production_state_t *state,
		uint64_t identity) {
	production_com2_service_t *service = state->com2_service;
	return service && service->spawn_initialized && !service->enrolled
		&& service->child.enrollment_identity == identity;
}

static int production_com2_unenroll(production_state_t *state,
		uint64_t identity, bool actor_done) {
	production_com2_service_t *service = state->com2_service;
	if(!service || !service->spawn_initialized
			|| service->child.enrollment_identity != identity)
		return -SYSCALL_ENOENT;
	if(service->enrolled) {
		if(!actor_done) return -SYSCALL_ENOENT;
		if(!service->service_reconciled) return -SYSCALL_EAGAIN;
		service->child.request_receive = 0;
		service->child.reply_send = 0;
		service->child.descriptor_slice = 0;
		service->child.descriptor_memory = 0;
		memset(service, 0, sizeof(*service));
		return 0;
	}
	uint64_t *handle = NULL;
	switch(service->registry_cleanup_stage) {
	case 0: handle = &service->child.request_receive; break;
	case 1: handle = &service->child.reply_send; break;
	case 2: handle = &service->child.descriptor_slice; break;
	case 3: handle = &service->child.descriptor_memory; break;
	default:
		if(!service->service_reconciled) return -SYSCALL_EAGAIN;
		if(ZERO_PRODUCTION_ADAPTER_INJECT_MASK != 0) {
			static const char marker[] =
				"zero: production adapter COM2 direct cleanup complete\n";
			(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
				sizeof(marker) - 1, 0, 0, 0, 0);
		}
		memset(service, 0, sizeof(*service));
		return 0;
	}
	if(*handle != 0) {
		int error = (int)zero_cap_close(*handle);
		if(error != 0) return error;
		*handle = 0;
	}
	service->registry_cleanup_stage++;
	return -SYSCALL_EAGAIN;
}

static int device_proposal_parse(uint64_t proposal,
		zero_experimental_device_identity_t request_identity,
		uint16_t expected_resource_count, uint64_t *receipt, uint64_t *control,
		uint64_t *bundle, uint64_t *pio, uint64_t *irq, uint64_t *mmio) {
	uint32_t cursor = 0;
	uint32_t records = 0;
	for(; records < 16; records++) {
		alignas(8) uint8_t record[128];
		int64_t span = zero_experimental_device_proposal_describe(proposal,
			cursor, record, sizeof(record), 0);
		if(span == 0) break;
		if(span < 8 || span > (int64_t)sizeof(record) || (span & 7))
			return -SYSCALL_EIO;
		const zero_experimental_device_record_header_t *header
			= (const void *)record;
		if(header->size < 8 || header->size > (uint32_t)span)
			return -SYSCALL_EIO;
		if(header->type == ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_SUMMARY) {
			if(header->size
					!= sizeof(zero_experimental_device_proposal_summary_record_t)
					|| *receipt != 0) return -SYSCALL_EIO;
			const zero_experimental_device_proposal_summary_record_t *summary
				= (const void *)record;
			if(!device_identity_equal(summary->request_identity, request_identity)
					|| summary->receipt_handle == 0
					|| summary->resource_count != expected_resource_count
					|| summary->output_install_count
						!= expected_resource_count + 2) return -SYSCALL_EIO;
			*receipt = summary->receipt_handle;
		} else if(header->type
				== ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_INSTALL) {
			if(header->size
					!= sizeof(zero_experimental_device_proposal_install_record_t))
				return -SYSCALL_EIO;
			const zero_experimental_device_proposal_install_record_t *install
				= (const void *)record;
			if(install->future_handle == 0) return -SYSCALL_EIO;
			switch(install->object_kind) {
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_CLAIM_CONTROL:
					if(install->target_table
							!= ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_MANAGER
							|| *control != 0) return -SYSCALL_EIO;
					*control = install->future_handle;
					break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_RESOURCE_BUNDLE:
					if(install->target_table
							!= ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_OWNER
							|| *bundle != 0) return -SYSCALL_EIO;
					*bundle = install->future_handle;
					break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_MMIO:
					if(install->target_table
							!= ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_OWNER
							|| !mmio || *mmio != 0) return -SYSCALL_EIO;
					*mmio = install->future_handle;
					break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_PIO:
					if(install->target_table
							!= ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_OWNER
							|| !pio || *pio != 0) return -SYSCALL_EIO;
					*pio = install->future_handle;
					break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_IRQ:
					if(install->target_table
							!= ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_OWNER
							|| !irq || *irq != 0) return -SYSCALL_EIO;
					*irq = install->future_handle;
					break;
			}
		}
		cursor += (uint32_t)span;
	}
	if(records == 16 || *receipt == 0 || *control == 0 || *bundle == 0
			|| (expected_resource_count == 1 && (!mmio || *mmio == 0))
			|| (expected_resource_count == 2
				&& (!pio || *pio == 0 || !irq || *irq == 0))) return -SYSCALL_EIO;
	return 0;
}

static zero_experimental_device_receipt_status_record_t device_receipt_read(
		uint64_t receipt, uint64_t failure) {
	zero_experimental_device_receipt_status_record_t status;
	int64_t result = zero_experimental_device_receipt_state_read(receipt,
		&status, sizeof(status), 0);
	if(result != sizeof(status)
			|| status.header.type
				!= ZERO_EXPERIMENTAL_DEVICE_RECORD_RECEIPT_STATUS
			|| status.header.size != sizeof(status)) fail(failure);
	return status;
}

static int device_com2_status_create(void *opaque, uint64_t *out_memory) {
	(void)opaque;
	int64_t memory = zero_memory_create(ZERO_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0);
	if(memory < 0) return (int)memory;
	*out_memory = (uint64_t)memory;
	return 0;
}

static int device_com2_status_map(void *opaque, uint64_t memory) {
	(void)opaque;
	return (int)zero_memory_map(memory,
		DEVICE_MANAGER_STATUS_VADDR, MEMORY_PROT_READ | MEMORY_PROT_WRITE);
}

static int device_com2_status_map_child(void *opaque, uint64_t memory,
		uint64_t process) {
	(void)opaque;
	int error = (int)zero_experimental_construction_memory_map_into_process(
		memory, process, DEVICE_CHILD_STATUS_VADDR,
		MEMORY_PROT_READ | MEMORY_PROT_WRITE);
	if(error != 0) return error;
	memset((void *)DEVICE_MANAGER_STATUS_VADDR, 0, ZERO_PAGE_SIZE);
	return 0;
}

static int device_com2_claim_propose(void *opaque, uint64_t process,
		uint64_t process_identity, uint64_t *out_proposal) {
	device_com2_spawn_context_t *context = opaque;
	const zero_experimental_device_view_resource_record_t *pio = NULL;
	const zero_experimental_device_view_resource_record_t *irq = NULL;
	for(uint16_t i = 0; i < 2; i++) {
		if(context->view->resources[i].resource_type
				== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO)
			pio = &context->view->resources[i];
		else if(context->view->resources[i].resource_type
				== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ)
			irq = &context->view->resources[i];
	}
	if(!pio || !irq) return -SYSCALL_EINVAL;
	device_com2_profile_t profile = { .header = {
		.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(profile.header) },
		.request_identity = { .low = DEVICE_COM2_REQUEST_IDENTITY_LOW,
			.high = process_identity ^ DEVICE_COM2_REQUEST_IDENTITY_HIGH_SALT },
		.resource_request_count = 2,
		.manager_control_install_tag = DEVICE_COM2_CONTROL_INSTALL_TAG,
		.target_bundle_install_tag = DEVICE_COM2_BUNDLE_INSTALL_TAG,
	} };
	zero_experimental_device_profile_resource_request_record_t pio_request = {
		.header = { .type
			= ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(pio_request) },
		.view_resource_key = pio->resource_key,
		.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO,
		.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
		.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK,
		.requested_length = 8,
		.type_request_word0 = ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_8,
		.output_install_tag = DEVICE_COM2_PIO_INSTALL_TAG,
	};
	zero_experimental_device_profile_resource_request_record_t irq_request = {
		.header = { .type
			= ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(irq_request) },
		.view_resource_key = irq->resource_key,
		.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ,
		.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
		.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK,
		.requested_length = 1,
		.type_request_word0 = ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE,
		.output_install_tag = DEVICE_COM2_IRQ_INSTALL_TAG,
	};
	if(pio_request.view_resource_key < irq_request.view_resource_key) {
		profile.resources[0] = pio_request;
		profile.resources[1] = irq_request;
	} else {
		profile.resources[0] = irq_request;
		profile.resources[1] = pio_request;
	}
	int64_t now = zero_syscall6(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0, 0);
	if(now < 0) return (int)now;
	int64_t proposal = zero_experimental_device_claim_propose(
		context->state->device_catalog, context->view->handle, process, &profile,
		sizeof(profile), (uint64_t)now + DEVICE_PROPOSAL_TTL_NS);
	if(proposal < 0) return (int)proposal;
	*out_proposal = (uint64_t)proposal;
	return 0;
}

static int device_com2_proposal_parse(void *opaque, uint64_t proposal,
		uint64_t *out_receipt, uint64_t *out_control,
		device_claim_spawn_outputs_t *out_outputs) {
	device_com2_spawn_context_t *context = opaque;
	uint64_t bundle = 0, pio_handle = 0, irq_handle = 0;
	zero_experimental_device_identity_t request_identity = {
		.low = DEVICE_COM2_REQUEST_IDENTITY_LOW,
		.high = context->child->process_identity
			^ DEVICE_COM2_REQUEST_IDENTITY_HIGH_SALT,
	};
	int error = device_proposal_parse(proposal, request_identity, 2, out_receipt,
		out_control, &bundle, &pio_handle, &irq_handle, NULL);
	if(error != 0) return error;
	*out_outputs = (device_claim_spawn_outputs_t) {
		.bundle = bundle,
		.pio = pio_handle,
		.irq = irq_handle,
	};
	return 0;
}

static int device_com2_claim_commit(void *opaque, uint64_t proposal) {
	(void)opaque;
	return (int)zero_experimental_device_claim_commit(proposal);
}

static int device_com2_receipt_wait(void *opaque, uint64_t receipt,
		uint32_t expected) {
	(void)opaque;
	zero_experimental_device_receipt_status_record_t status;
	int64_t result = zero_experimental_device_receipt_state_read(receipt,
		&status, sizeof(status), 0);
	if(result != sizeof(status)
			|| status.header.type
				!= ZERO_EXPERIMENTAL_DEVICE_RECORD_RECEIPT_STATUS
			|| status.header.size != sizeof(status)) return -SYSCALL_EIO;
	if(status.state != expected) {
		if(status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED
				|| status.state
					== ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_QUARANTINED
				|| status.state
					== ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_REMOVED)
			return -SYSCALL_EIO;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(expected == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED
			&& (status.commit_errno != 0 || (status.claim_identity.low == 0
				&& status.claim_identity.high == 0))) return -SYSCALL_EIO;
	return 0;
}

static int device_com2_proposal_close(void *opaque, uint64_t proposal) {
	(void)opaque;
	return (int)zero_cap_close(proposal);
}

static int device_com2_control_revoke(void *opaque, uint64_t control) {
	(void)opaque;
	int64_t result = zero_experimental_device_control_revoke(control, 8, 0);
	return result == 0 || result == -SYSCALL_EINPROGRESS ? 0 : (int)result;
}

static int device_com2_receipt_forget(void *opaque, uint64_t receipt) {
	(void)opaque;
	return (int)zero_experimental_device_receipt_forget(receipt);
}

static int device_com2_handle_close(void *opaque, uint64_t handle) {
	(void)opaque;
	return (int)zero_cap_close(handle);
}

static int device_com2_status_unmap(void *opaque, uint64_t memory) {
	(void)opaque;
	return (int)zero_memory_unmap(memory);
}

static const device_claim_spawn_ops_t device_com2_claim_ops = {
	.status_create = device_com2_status_create,
	.status_map = device_com2_status_map,
	.status_map_child = device_com2_status_map_child,
	.claim_propose = device_com2_claim_propose,
	.proposal_parse = device_com2_proposal_parse,
	.claim_commit = device_com2_claim_commit,
	.receipt_wait = device_com2_receipt_wait,
	.proposal_close = device_com2_proposal_close,
	.control_revoke = device_com2_control_revoke,
	.receipt_forget = device_com2_receipt_forget,
	.handle_close = device_com2_handle_close,
	.status_unmap = device_com2_status_unmap,
};

static int device_vga_status_map(void *opaque, uint64_t memory) {
	(void)opaque;
	return (int)zero_memory_map(memory, DEVICE_VGA_MANAGER_STATUS_VADDR,
		MEMORY_PROT_READ | MEMORY_PROT_WRITE);
}

static int device_vga_status_map_child(void *opaque, uint64_t memory,
		uint64_t process) {
	(void)opaque;
	int error = (int)zero_experimental_construction_memory_map_into_process(
		memory, process, DEVICE_CHILD_STATUS_VADDR,
		MEMORY_PROT_READ | MEMORY_PROT_WRITE);
	if(error != 0) return error;
	memset((void *)DEVICE_VGA_MANAGER_STATUS_VADDR, 0, ZERO_PAGE_SIZE);
	return 0;
}

static int device_vga_claim_propose(void *opaque, uint64_t process,
		uint64_t process_identity, uint64_t *out_proposal) {
	device_vga_spawn_context_t *context = opaque;
	device_vga_profile_t profile = {
		.header = {
			.header = {
				.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(profile.header),
			},
			.request_identity = {
				.low = DEVICE_VGA_REQUEST_IDENTITY_LOW,
				.high = process_identity ^ DEVICE_VGA_REQUEST_IDENTITY_HIGH_SALT,
			},
			.resource_request_count = 1,
			.manager_control_install_tag = DEVICE_VGA_CONTROL_INSTALL_TAG,
			.target_bundle_install_tag = DEVICE_VGA_BUNDLE_INSTALL_TAG,
		},
		.resource = {
			.header = {
				.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(profile.resource),
			},
			.view_resource_key = context->view->resources[0].resource_key,
			.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO,
			.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
			.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP,
			.requested_length = ZERO_PAGE_SIZE,
			.type_request_word0 = ZERO_PAGE_SIZE,
			.type_request_word1 = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
			.output_install_tag = DEVICE_VGA_MMIO_INSTALL_TAG,
		},
	};
	int64_t now = zero_syscall6(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0, 0);
	if(now < 0) return (int)now;
	int64_t proposal = zero_experimental_device_claim_propose(
		context->state->device_catalog, context->view->handle, process, &profile,
		sizeof(profile), (uint64_t)now + DEVICE_PROPOSAL_TTL_NS);
	if(proposal < 0) return (int)proposal;
	*out_proposal = (uint64_t)proposal;
	return 0;
}

static int device_vga_proposal_parse(void *opaque, uint64_t proposal,
		uint64_t *out_receipt, uint64_t *out_control,
		device_claim_spawn_outputs_t *out_outputs) {
	device_vga_spawn_context_t *context = opaque;
	zero_experimental_device_identity_t request_identity = {
		.low = DEVICE_VGA_REQUEST_IDENTITY_LOW,
		.high = context->claim.owner_process_identity
			^ DEVICE_VGA_REQUEST_IDENTITY_HIGH_SALT,
	};
	uint64_t bundle = 0, mmio = 0;
	int error = device_proposal_parse(proposal, request_identity, 1, out_receipt,
		out_control, &bundle, NULL, NULL, &mmio);
	if(error != 0) return error;
	*out_outputs = (device_claim_spawn_outputs_t) {
		.bundle = bundle,
		.mmio = mmio,
	};
	return 0;
}

static const device_claim_spawn_ops_t device_vga_claim_ops = {
	.status_create = device_com2_status_create,
	.status_map = device_vga_status_map,
	.status_map_child = device_vga_status_map_child,
	.claim_propose = device_vga_claim_propose,
	.proposal_parse = device_vga_proposal_parse,
	.claim_commit = device_com2_claim_commit,
	.receipt_wait = device_com2_receipt_wait,
	.proposal_close = device_com2_proposal_close,
	.control_revoke = device_com2_control_revoke,
	.receipt_forget = device_com2_receipt_forget,
	.handle_close = device_com2_handle_close,
	.status_unmap = device_com2_status_unmap,
};

static int device_vga_spawn_prepare(void *opaque, uint64_t process,
		uint64_t process_identity) {
	device_vga_spawn_context_t *context = opaque;
	device_claim_spawn_outputs_t outputs;
	int error = device_claim_spawn_prepare_step(&context->claim,
		&device_vga_claim_ops, context, process, process_identity, &outputs);
	if(error == DEVICE_CLAIM_SPAWN_PENDING) return SPAWN_OPERATION_PENDING;
	if(error != 0) return error;
	device_child_bootstrap_t *bootstrap
		= (void *)context->spawn.loader_staging_address;
	bootstrap->bundle = outputs.bundle;
	bootstrap->mmio = outputs.mmio;
	return 0;
}

static int device_vga_spawn_abort(void *opaque) {
	device_vga_spawn_context_t *context = opaque;
	int error = device_claim_spawn_abort_step(&context->claim,
		&device_vga_claim_ops, context);
	return error == DEVICE_CLAIM_SPAWN_PENDING ? SPAWN_OPERATION_PENDING : error;
}

static int device_vga_spawn_commit(void *opaque) {
	device_vga_spawn_context_t *context = opaque;
	return device_claim_spawn_commit(&context->claim);
}

static void device_com2_sync_claim(device_com2_spawn_context_t *context);

static int production_com2_reconcile(production_state_t *state,
		const supervisor_runtime_reconcile_request_t *request) {
	production_com2_service_t *service = state->com2_service;
	if(service->token.slot != request->token.slot
			|| service->token.incarnation != request->token.incarnation
			|| service->child.process_identity != request->process_identity)
		return -SYSCALL_EINVAL;
	int error = service_waitset_unbind(state, PRODUCTION_SUPERVISOR_SLOT_COM2,
		&service->endpoint_bound, &service->process_bound);
	if(error != 0) return error;
	if(service->context.claim.ownership_transferred)
		error = device_claim_spawn_owner_dead_cleanup_step(
			&service->context.claim, &device_com2_claim_ops, &service->context,
			request->process_identity);
	else error = device_claim_spawn_abort_step(&service->context.claim,
		&device_com2_claim_ops, &service->context);
	device_com2_sync_claim(&service->context);
	if(error == DEVICE_CLAIM_SPAWN_PENDING)
		return SUPERVISOR_RUNTIME_OP_IDLE;
	if(error != 0) return error;
	if(service->view.handle != 0) {
		error = (int)zero_cap_close(service->view.handle);
		if(error != 0) return error;
		service->view.handle = 0;
	}
	service->service_reconciled = true;
	if(ZERO_PRODUCTION_ADAPTER_INJECT_MASK != 0) {
		static const char marker[] =
			"zero: production adapter COM2 reconcile complete\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
	}
	return SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static int production_com2_process_request(production_state_t *state,
		uint32_t incarnation) {
	production_com2_service_t *service = state->com2_service;
	if(!service->endpoint_bound || service->token.incarnation != incarnation)
		return -SYSCALL_EINVAL;
	return zero_experimental_registry_actor_process_one(&state->actor,
		service->child.enrollment_identity);
}

static void device_com2_sync_claim(device_com2_spawn_context_t *context) {
	context->child->status_memory = context->claim.status_memory;
	context->child->receipt = context->claim.receipt;
	context->child->control = context->claim.control;
}

static void device_com2_registry_prepare(production_state_t *state,
		production_device_child_t *child,
		uint64_t enrollment_identity, uint64_t expected_previous_generation) {
	registry_key_t key = {
		.name_length = 11,
		.interface_id = {0x73, 0x65, 0x72, 0x69, 0x61, 0x6c, 0x01},
		.name = {'s', 'e', 'r', 'i', 'a', 'l', '/', 'c', 'o', 'm', '2'},
	};
	child->enrollment_identity = enrollment_identity;
	registry_descriptor_create(state, &child->descriptor_memory,
		&child->descriptor_slice, &child->descriptor_token,
		&child->descriptor_scratch_address, true, &key, 32,
		expected_previous_generation,
		DEVICE_COM2_AUDIT_COOKIE ^ expected_previous_generation);
	child->request_receive = endpoint_create(state, 0);
	child->reply_send = endpoint_create(state, 0);
}

static int device_com2_spawn_prepare(void *opaque, uint64_t process,
		uint64_t process_identity) {
	device_com2_spawn_context_t *context = opaque;
	if((ZERO_PRODUCTION_ADAPTER_INJECT_MASK
			& PRODUCTION_ADAPTER_INJECT_COM2_PRE_START)
			&& !(context->state->adapter_inject_hits
				& PRODUCTION_ADAPTER_INJECT_COM2_PRE_START)) {
		context->state->adapter_inject_hits
			|= PRODUCTION_ADAPTER_INJECT_COM2_PRE_START;
		static const char marker[] =
			"zero: production adapter injected COM2 pre-start failure\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
		return -SYSCALL_EIO;
	}
	production_device_child_t *child = context->child;
	child->process = process;
	child->process_identity = process_identity;
	child->ready_nonce = process_identity ^ child->audit_cookie
		^ DEVICE_READY_NONCE_SALT;
	child->generation = context->generation;
	device_child_bootstrap_t *bootstrap
		= (void *)context->spawn.loader_staging_address;
	bootstrap->process_identity = process_identity;
	bootstrap->audit_cookie = child->audit_cookie;
	bootstrap->ready_nonce = child->ready_nonce;
	bootstrap->generation = child->generation;
	device_claim_spawn_outputs_t outputs;
	int error = device_claim_spawn_prepare_step(&context->claim,
		&device_com2_claim_ops, context, process, process_identity, &outputs);
	device_com2_sync_claim(context);
	if(error == DEVICE_CLAIM_SPAWN_PENDING) return SPAWN_OPERATION_PENDING;
	if(error != 0) return error;
	if((ZERO_PRODUCTION_ADAPTER_INJECT_MASK
			& PRODUCTION_ADAPTER_INJECT_COM2_MASK) != 0
			&& (context->state->adapter_inject_hits
				& PRODUCTION_ADAPTER_INJECT_COM2_MASK)
				== (ZERO_PRODUCTION_ADAPTER_INJECT_MASK
					& PRODUCTION_ADAPTER_INJECT_COM2_MASK)) {
		static const char marker[] =
			"zero: production adapter COM2 recovery claim prepared\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
	}
	bootstrap->bundle = outputs.bundle;
	bootstrap->pio = outputs.pio;
	bootstrap->irq = outputs.irq;
	return 0;
}

static int device_com2_spawn_abort(void *opaque) {
	device_com2_spawn_context_t *context = opaque;
	int error = device_claim_spawn_abort_step(&context->claim,
		&device_com2_claim_ops, context);
	device_com2_sync_claim(context);
	if(error == DEVICE_CLAIM_SPAWN_PENDING) return SPAWN_OPERATION_PENDING;
	return error;
}

static int device_com2_spawn_commit(void *opaque) {
	device_com2_spawn_context_t *context = opaque;
	return device_claim_spawn_commit(&context->claim);
}

static void production_com2_spawn_result(
		const production_com2_service_t *service,
		supervisor_runtime_spawn_result_t *out_result) {
	*out_result = (supervisor_runtime_spawn_result_t) {
		.process_handle = service->spawn_result.process_handle,
		.process_identity = service->spawn_result.process_identity,
		.handle_count = service->spawn_result.cleanup_handle_count,
		.started = service->spawn_result.started,
	};
	memcpy(out_result->handles, service->spawn_result.cleanup_handles,
		service->spawn_result.cleanup_handle_count * sizeof(out_result->handles[0]));
}

static int production_com2_pre_start_cleanup(production_state_t *state,
		production_com2_service_t *service) {
	spawn_status_t cleanup = spawn_transaction_cleanup_local(
		&service->spawn_transaction, &zero_spawn_syscall_nonblocking_ops,
		&service->context.spawn);
	device_com2_sync_claim(&service->context);
	if(cleanup != SPAWN_OK) return SUPERVISOR_RUNTIME_OP_IDLE;
	uint64_t *handle = NULL;
	switch(service->registry_cleanup_stage) {
	case 0: handle = &service->child.request_receive; break;
	case 1: handle = &service->child.reply_send; break;
	case 2: handle = &service->child.descriptor_slice; break;
	case 3: handle = &service->child.descriptor_memory; break;
	case 4: handle = &service->view.handle; break;
	default: {
		int error = service->pending_error != 0
			? service->pending_error : -SYSCALL_EIO;
		memset(service, 0, sizeof(*service));
		return error;
	}
	}
	if(*handle != 0) {
		int error = (int)zero_cap_close(*handle);
		if(error != 0) return SUPERVISOR_RUNTIME_OP_IDLE;
		*handle = 0;
	}
	service->registry_cleanup_stage++;
	(void)state;
	return SUPERVISOR_RUNTIME_OP_IDLE;
}

static int production_com2_spawn(production_state_t *state,
		const supervisor_runtime_spawn_request_t *runtime_request,
		supervisor_runtime_spawn_result_t *out_result) {
	production_com2_service_t *service = state->com2_service;
	if(!service->spawn_initialized) {
		if(service->view.handle != 0 || service->child.process != 0
				|| service->context.claim.status_memory != 0
				|| service->context.claim.ownership_transferred) fail(0x17a);
		memset(service, 0, sizeof(*service));
		if((ZERO_PRODUCTION_ADAPTER_INJECT_MASK
				& PRODUCTION_ADAPTER_INJECT_COM2_MASK) != 0
				&& (state->adapter_inject_hits
					& PRODUCTION_ADAPTER_INJECT_COM2_MASK)
					== (ZERO_PRODUCTION_ADAPTER_INJECT_MASK
						& PRODUCTION_ADAPTER_INJECT_COM2_MASK)) {
			static const char marker[] =
				"zero: production adapter COM2 recovery incarnation started\n";
			(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
				sizeof(marker) - 1, 0, 0, 0, 0);
		}
		service->token = runtime_request->token;
		service->view = device_find_com2(state->device_catalog);
		production_device_view_t *view = &service->view;
		uint64_t generation = state->com2_registry_generation + 1;
		production_device_child_t *child = &service->child;
		child->audit_cookie = DEVICE_COM2_AUDIT_COOKIE;
		device_com2_registry_prepare(state, child,
			runtime_request->enrollment_identity,
			state->com2_registry_generation);
		size_t code_size = (size_t)(production_experimental_com2_child_end
			- production_experimental_com2_child_start);
		if(code_size == 0 || code_size > ZERO_PAGE_SIZE) fail(0xe6);
		service->spawn_image = (zero_experimental_native_image_t) {
			.entry_point = DEVICE_CHILD_CODE_VADDR,
			.segment_count = 1,
			.segments = { {
				.virtual_address = DEVICE_CHILD_CODE_VADDR,
				.memory_size = ZERO_PAGE_SIZE,
				.data_size = code_size,
				.protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX,
			} },
		};
		service->spawn_bootstrap = (device_child_bootstrap_t) {
			.magic = DEVICE_BOOTSTRAP_MAGIC,
			.version = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
			.kind = DEVICE_BOOTSTRAP_COM2,
			.size = sizeof(service->spawn_bootstrap),
			.deadline_ns = device_now(0x127) + DEVICE_WAIT_NS,
			.registry_descriptor_token = child->descriptor_token,
			.registry_expected_generation = generation,
		};
		service->spawn_installs[0] = (spawn_cap_install_t) {
			.source_handle = child->request_receive,
			.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(device_child_bootstrap_t,
				registry_request_send),
			.operation = SPAWN_CAP_DERIVE,
			.expected_object_type = SPAWN_OBJECT_ENDPOINT,
		};
		service->spawn_installs[1] = (spawn_cap_install_t) {
			.source_handle = child->reply_send,
			.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
			.bootstrap_tag = offsetof(device_child_bootstrap_t,
				registry_reply_receive),
			.operation = SPAWN_CAP_DERIVE,
			.expected_object_type = SPAWN_OBJECT_ENDPOINT,
		};
		service->context = (device_com2_spawn_context_t) {
			.spawn = {
				.resource_domain = state->root_resource_domain,
				.process_rights
					= ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
					| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
					| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
					| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
					| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
					| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
					| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
					| CAP_RIGHT_CLOSE,
				.process_capability_flags = CAP_ENTRY_REVOCABLE,
				.thread_rights
					= ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
					| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
					| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
					| CAP_RIGHT_CLOSE,
				.thread_capability_flags = CAP_ENTRY_REVOCABLE,
				.abi_identity
					= ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
				.loader_staging_address = CHILD_LOADER_STAGING_VADDR,
			},
			.state = state,
			.view = view,
			.child = child,
			.generation = generation,
		};
		service->spawn_request = (spawn_request_t) {
			.image_bytes = production_experimental_com2_child_start,
			.image_size = code_size,
			.image = &service->spawn_image,
			.audit_cookie = child->audit_cookie,
			.stack_address = DEVICE_CHILD_STACK_BASE,
			.stack_size = ZERO_PAGE_SIZE,
			.stack_pointer = DEVICE_CHILD_STACK_BASE + ZERO_PAGE_SIZE - 16,
			.bootstrap_address = DEVICE_CHILD_BOOTSTRAP_VADDR,
			.bootstrap_bytes = &service->spawn_bootstrap,
			.bootstrap_size = sizeof(service->spawn_bootstrap),
			.cap_installs = service->spawn_installs,
			.cap_install_count = 2,
			.prepare_start = device_com2_spawn_prepare,
			.prepare_start_abort = device_com2_spawn_abort,
			.prepare_start_commit = device_com2_spawn_commit,
			.prepare_start_context = &service->context,
		};
		spawn_transaction_init(&service->spawn_transaction);
		if(spawn_transaction_begin(&service->spawn_transaction,
				&service->spawn_request, &zero_spawn_syscall_nonblocking_ops,
				&service->context.spawn) != SPAWN_IN_PROGRESS) fail(0x133);
		service->spawn_initialized = true;
	} else if(service->token.slot != runtime_request->token.slot
			|| service->token.incarnation != runtime_request->token.incarnation)
		return -SYSCALL_EINVAL;

	if(service->pending_error != 0 && !service->spawn_result.started)
		return production_com2_pre_start_cleanup(state, service);
	spawn_status_t status = spawn_transaction_step(&service->spawn_transaction,
		&service->spawn_result);
	if(status == SPAWN_IN_PROGRESS) return SUPERVISOR_RUNTIME_OP_IDLE;
	if(status != SPAWN_OK || service->spawn_result.installed_capability_count != 2) {
		int error = service->spawn_result.operation_error != 0
			? service->spawn_result.operation_error : -SYSCALL_EIO;
		if(service->spawn_result.started) {
			production_com2_spawn_result(service, out_result);
			service->spawn_finalized = true;
			return error;
		}
		service->pending_error = error;
		service->registry_cleanup_stage = 0;
		return production_com2_pre_start_cleanup(state, service);
	}
	if((ZERO_PRODUCTION_ADAPTER_INJECT_MASK
			& PRODUCTION_ADAPTER_INJECT_COM2_MASK) != 0
			&& (state->adapter_inject_hits & PRODUCTION_ADAPTER_INJECT_COM2_MASK)
				== (ZERO_PRODUCTION_ADAPTER_INJECT_MASK
					& PRODUCTION_ADAPTER_INJECT_COM2_MASK)) {
		static const char marker[] =
			"zero: production adapter COM2 recovery spawn complete\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
	}
	if(service->spawn_finalized) return -SYSCALL_EALREADY;
	production_device_child_t *child = &service->child;
	child->process = service->spawn_result.process_handle;
	child->process_identity = service->spawn_result.process_identity;
	if((ZERO_PRODUCTION_ADAPTER_INJECT_MASK
			& PRODUCTION_ADAPTER_INJECT_COM2_POST_START)
			&& !(state->adapter_inject_hits
				& PRODUCTION_ADAPTER_INJECT_COM2_POST_START)) {
		state->adapter_inject_hits |= PRODUCTION_ADAPTER_INJECT_COM2_POST_START;
		static const char marker[] =
			"zero: production adapter injected COM2 post-start failure\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
		production_com2_spawn_result(service, out_result);
		service->spawn_finalized = true;
		return -SYSCALL_EIO;
	}
	zero_experimental_registry_actor_enrollment_t enrollment = {
		.identity = child->enrollment_identity,
		.process_install_capability = child->process,
		.request_receive_endpoint = child->request_receive,
		.reply_send_endpoint = child->reply_send,
		.descriptor_slice = child->descriptor_slice,
		.descriptor_memory = child->descriptor_memory,
		.descriptor_token = child->descriptor_token,
		.descriptor_scratch_address = child->descriptor_scratch_address,
		.descriptor_size = ZERO_PAGE_SIZE,
		.provider = true,
	};
	registry_status_t enroll_status = zero_experimental_registry_actor_enroll(
		&state->actor, &enrollment);
	if(enroll_status != REGISTRY_OK) {
		production_com2_spawn_result(service, out_result);
		service->spawn_finalized = true;
		return -SYSCALL_EIO;
	}
	service->enrolled = true;
	if(ZERO_PRODUCTION_ADAPTER_INJECT_MASK != 0) {
		static const char marker[] =
			"zero: production adapter COM2 recovery enrollment complete\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
	}
	if(state->service_waitset != 0) {
		int error = service_waitset_bind_result(state,
			PRODUCTION_SUPERVISOR_SLOT_COM2, child->request_receive,
			child->process, &service->endpoint_bound, &service->process_bound);
		if(error != 0) {
			production_com2_spawn_result(service, out_result);
			service->spawn_finalized = true;
			return error;
		}
	}
	production_com2_spawn_result(service, out_result);
	service->spawn_finalized = true;
	return SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static void production_com2_transmit_once(production_state_t *state,
		uint16_t role) {
	production_com2_service_t *service = state->com2_service;
	production_device_child_t *child = &service->child;
	volatile device_driver_status_t *status
		= (void *)DEVICE_MANAGER_STATUS_VADDR;
	bool stale = role == ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_STALE_CLIENT;
	production_child_t *serial_client = stale ? &state->com2_stale_client
		: &(production_child_t){0};
	uint64_t completion_sequence = status->shutdown;
	(void)child_spawn(state, serial_client, role,
		++state->next_client_identity, child->generation, 0, false);
	wait_for_request(serial_client);
	if(zero_experimental_registry_actor_process_one(&state->actor,
			serial_client->enrollment_identity) != 0) fail(0x151);
	if(!stale) production_child_finish(state, serial_client, CLIENT_AUDIT_COOKIE,
		0x152);
	uint64_t serial_deadline = device_now(0x153) + DEVICE_WAIT_NS;
	while(status->shutdown == completion_sequence) {
		if(status->state != DEVICE_DRIVER_READY)
			fail(0x180 + (status->error & 31));
		if(device_now(0x154) >= serial_deadline) fail(0x155);
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
}

static void production_com2_reject_malformed(production_state_t *state) {
	volatile device_driver_status_t *status
		= (void *)DEVICE_MANAGER_STATUS_VADDR;
	uint64_t completion_sequence = status->shutdown;
	production_child_t client;
	(void)child_spawn(state, &client,
		ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_MALFORMED,
		++state->next_client_identity, state->com2_service->child.generation,
		0, false);
	wait_for_request(&client);
	if(zero_experimental_registry_actor_process_one(&state->actor,
			client.enrollment_identity) != 0) fail(0x17e);
	production_child_finish(state, &client, CLIENT_AUDIT_COOKIE, 0x17f);
	for(uint32_t i = 0; i < 64; i++)
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	if(status->shutdown != completion_sequence
			|| status->state != DEVICE_DRIVER_READY) fail(0x181);
}

static bool production_com2_activate(production_state_t *state) {
	production_com2_service_t *service = state->com2_service;
	production_device_child_t *child = &service->child;
	volatile device_driver_status_t *status
		= (void *)DEVICE_MANAGER_STATUS_VADDR;
	if(!service->ready_accepted) {
		if(status->state == 0) return false;
		if(status->state != DEVICE_DRIVER_READY)
			fail(0x160 + (status->error & 15));
		if(status->magic != DEVICE_STATUS_MAGIC
				|| status->version != ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH
				|| status->kind != DEVICE_BOOTSTRAP_COM2
				|| status->size != sizeof(*status)
				|| status->process_identity != child->process_identity
				|| status->audit_cookie != child->audit_cookie
				|| status->ready_nonce != child->ready_nonce
				|| status->generation != child->generation || status->error != 0)
			fail(0x14d);
		zero_experimental_device_receipt_status_record_t committed
			= device_receipt_read(child->receipt, 0x137);
		if(committed.state != ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED)
			fail(0x138);
		zero_experimental_device_receipt_status_record_t control_status;
		if(zero_experimental_device_control_state_read(child->control,
				&control_status, sizeof(control_status), 0)
					!= sizeof(control_status)
				|| control_status.state
					!= ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED) fail(0x139);
		status->shutdown = DEVICE_DRIVER_READY_ACCEPTED;
		service->ready_accepted = true;
		return true;
	}
	zero_experimental_endpoint_inspect_descriptor_t inspect = {
		.size = sizeof(inspect),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
	};
	if(zero_experimental_endpoint_inspect(child->request_receive, &inspect) != 0)
		fail(0x14f);
	if(inspect.queue_count == 0) return false;
	if(zero_experimental_registry_actor_process_one(&state->actor,
			child->enrollment_identity) != 0) fail(0x14f);
	if(supervisor_runtime_mark_published(&state->supervisor, service->token)
			!= SUPERVISOR_RUNTIME_OK) fail(0x17b);
	state->com2_registry_generation = child->generation;
	return true;
}

static void production_com2_activate_until_published(production_state_t *state) {
	for(uint32_t i = 0; i < PRODUCTION_POLL_LIMIT; i++) {
		(void)production_com2_activate(state);
		if(state->supervisor.slots[PRODUCTION_SUPERVISOR_SLOT_COM2].state
				== SUPERVISOR_RUNTIME_RUNNING_PUBLISHED) return;
		(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	fail(0x136);
}

static void production_com2_acceptance_transmit(production_state_t *state,
		bool crash) {
	production_com2_activate_until_published(state);
	production_com2_transmit_once(state, crash
		? ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_STALE_CLIENT
		: ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT);
	if(crash) return;
	production_com2_transmit_once(state,
		ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT_SECOND);
	production_com2_reject_malformed(state);
	static const char serial_marker[] =
		"zero: production experimental COM2 serial service verified\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)serial_marker,
			sizeof(serial_marker) - 1, 0, 0, 0, 0)
			!= (int64_t)(sizeof(serial_marker) - 1)) fail(0x178);
	static const char marker[] =
		"zero: production experimental COM2 claim verified\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0) != (int64_t)(sizeof(marker) - 1))
		fail(0x14c);
	static const char ready_marker[] =
		"zero: production experimental COM2 driver READY verified\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)ready_marker,
			sizeof(ready_marker) - 1, 0, 0, 0, 0)
			!= (int64_t)(sizeof(ready_marker) - 1)) fail(0x14e);
}

static void production_experimental_com2_supervised(production_state_t *state) {
	const supervisor_runtime_policy_t policy = {
		.restart_budget = COM2_RESTART_BUDGET,
		.base_backoff_ns = COM2_BASE_BACKOFF_NS,
		.maximum_backoff_ns = COM2_MAXIMUM_BACKOFF_NS,
		.stable_after_ns = COM2_STABLE_AFTER_NS,
	};
	supervisor_runtime_token_t token;
	if(supervisor_runtime_start_with_policy(&state->supervisor,
			PRODUCTION_SUPERVISOR_SLOT_COM2, COM2_SERVICE_COOKIE, &policy, &token)
			!= SUPERVISOR_RUNTIME_OK) fail(0x156);
	supervisor_poll_until(state, PRODUCTION_SUPERVISOR_SLOT_COM2,
		SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	production_com2_acceptance_transmit(state, true);
	token = state->com2_service->token;
	if(supervisor_runtime_fault(&state->supervisor, token,
			SUPERVISOR_EXIT_REASON_TERMINATED) != SUPERVISOR_RUNTIME_OK)
		fail(0x157);
	supervisor_poll_until(state, PRODUCTION_SUPERVISOR_SLOT_COM2,
		SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	production_child_finish(state, &state->com2_stale_client,
		CLIENT_AUDIT_COOKIE, 0x170);
	production_com2_acceptance_transmit(state, false);
	token = state->com2_service->token;
	if(supervisor_runtime_fault(&state->supervisor, token,
			SUPERVISOR_EXIT_REASON_TERMINATED) != SUPERVISOR_RUNTIME_OK)
		fail(0x17d);
	supervisor_poll_until(state, PRODUCTION_SUPERVISOR_SLOT_COM2,
		SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	production_com2_activate_until_published(state);
}

static bool production_vga_cleanup(production_device_view_t *view,
		device_vga_spawn_context_t *context, spawn_transaction_t *transaction,
		spawn_result_t *result, bool terminate) {
	bool clean = true;
	if(result->started && terminate) {
		int64_t error = zero_experimental_construction_process_terminate(
			result->process_handle, -1);
		if(error != 0 && error != -SYSCALL_EALREADY) clean = false;
	}
	if(result->started) {
		zero_experimental_wait_process_wait_descriptor_t wait = {
			.size = sizeof(wait),
			.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
			.deadline_ns = device_now(0x112) + DEVICE_WAIT_NS,
		};
		if(zero_experimental_wait_process_wait(result->process_handle, &wait) != 0
				|| wait.exit_record.process_identity
					!= result->process_identity) clean = false;
		int claim_error = context->claim.ownership_transferred
			? device_claim_spawn_owner_dead_cleanup(&context->claim,
				&device_vga_claim_ops, context, result->process_identity)
			: device_claim_spawn_abort(&context->claim, &device_vga_claim_ops,
				context);
		if(claim_error != 0) clean = false;
	} else if(device_claim_spawn_abort(&context->claim, &device_vga_claim_ops,
			context) != 0) clean = false;
	if(spawn_transaction_cleanup_local(transaction, &zero_spawn_syscall_ops,
			&context->spawn) != SPAWN_OK) clean = false;
	if(result->process_handle != 0) {
		uint64_t process = result->process_handle;
		if(spawn_result_close_process(result, &zero_spawn_syscall_ops,
				&context->spawn) != 0) clean = false;
		else for(uint32_t i = 0; i < transaction->ledger_count; i++) {
			spawn_ledger_entry_t *entry = &transaction->ledger[i];
			if(entry->occupied && entry->type == SPAWN_RESOURCE_PROCESS
					&& entry->handle == process) entry->occupied = false;
		}
	}
	if(view->handle != 0) {
		if(zero_cap_close(view->handle) != 0) clean = false;
		else view->handle = 0;
	}
	for(uint32_t i = 0; i < transaction->ledger_count; i++)
		if(transaction->ledger[i].occupied) clean = false;
	return clean && context->claim.stage == DEVICE_CLAIM_SPAWN_IDLE
		&& context->claim.status_memory == 0 && !context->claim.status_mapped
		&& context->claim.proposal == 0 && context->claim.receipt == 0
		&& context->claim.control == 0 && context->spawn.loader_staging_memory == 0
		&& result->process_handle == 0 && view->handle == 0;
}

static void production_experimental_vga_smoke(production_state_t *state) {
	production_device_view_t view = device_find_vga(state->device_catalog);
	size_t code_size = (size_t)(production_experimental_vga_child_end
		- production_experimental_vga_child_start);
	if(code_size == 0 || code_size > ZERO_PAGE_SIZE) fail(0xe6);
	zero_experimental_native_image_t image = {
		.entry_point = DEVICE_CHILD_CODE_VADDR,
		.segment_count = 1,
		.segments = { {
			.virtual_address = DEVICE_CHILD_CODE_VADDR,
			.memory_size = ZERO_PAGE_SIZE,
			.data_size = code_size,
			.protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX,
		} },
	};
	device_child_bootstrap_t bootstrap = {
		.magic = DEVICE_BOOTSTRAP_MAGIC,
		.version = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		.kind = DEVICE_BOOTSTRAP_VGA,
		.size = 64,
	};
	device_vga_spawn_context_t context = {
		.spawn = {
			.resource_domain = state->root_resource_domain,
			.process_rights
				= ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
				| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
				| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
				| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
				| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
				| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
				| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
				| CAP_RIGHT_CLOSE,
			.process_capability_flags = CAP_ENTRY_REVOCABLE,
			.thread_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
				| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
				| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
				| CAP_RIGHT_CLOSE,
			.thread_capability_flags = CAP_ENTRY_REVOCABLE,
			.abi_identity
				= ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
			.loader_staging_address = CHILD_LOADER_STAGING_VADDR,
		},
		.state = state,
		.view = &view,
	};
	spawn_request_t request = {
		.image_bytes = production_experimental_vga_child_start,
		.image_size = code_size,
		.image = &image,
		.audit_cookie = DEVICE_VGA_AUDIT_COOKIE,
		.stack_address = DEVICE_CHILD_STACK_BASE,
		.stack_size = ZERO_PAGE_SIZE,
		.stack_pointer = DEVICE_CHILD_STACK_BASE + ZERO_PAGE_SIZE - 16,
		.bootstrap_address = DEVICE_CHILD_BOOTSTRAP_VADDR,
		.bootstrap_bytes = &bootstrap,
		.bootstrap_size = 64,
		.prepare_start = device_vga_spawn_prepare,
		.prepare_start_abort = device_vga_spawn_abort,
		.prepare_start_commit = device_vga_spawn_commit,
		.prepare_start_context = &context,
	};
	spawn_transaction_t transaction;
	spawn_result_t result = {0};
	spawn_transaction_init(&transaction);
	spawn_status_t spawn_status = spawn_transaction_run(&transaction, &request,
		&zero_spawn_syscall_ops, &context.spawn, &result);
	bool injected = (ZERO_PRODUCTION_ADAPTER_INJECT_MASK
		& PRODUCTION_ADAPTER_INJECT_VGA_POST_START) != 0;
	bool success = spawn_status == SPAWN_OK && result.started
		&& result.cleanup_handle_count == 0;
	volatile uint64_t *status = (void *)DEVICE_VGA_MANAGER_STATUS_VADDR;
	if(success && injected) {
		state->adapter_inject_hits |= PRODUCTION_ADAPTER_INJECT_VGA_POST_START;
		static const char marker[] =
			"zero: production adapter injected VGA post-start failure\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
		success = false;
	}
	for(uint32_t i = 0; success && status[0] != 1; i++) {
		if(i == PRODUCTION_POLL_LIMIT) success = false;
		else (void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	if(success) {
		zero_experimental_device_receipt_status_record_t receipt;
		zero_experimental_device_receipt_status_record_t control;
		if(zero_experimental_device_receipt_state_read(context.claim.receipt,
				&receipt, sizeof(receipt), 0) != sizeof(receipt)
				|| receipt.state != ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED
				|| zero_experimental_device_control_state_read(context.claim.control,
					&control, sizeof(control), 0) != sizeof(control)
				|| control.state != ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED)
			success = false;
	}
	if(success) {
		int64_t revoke = zero_experimental_device_control_revoke(
			context.claim.control, 7, 0);
		if(revoke != 0 && revoke != -SYSCALL_EINPROGRESS) success = false;
		else status[1] = 1;
	}
	bool clean = production_vga_cleanup(&view, &context, &transaction, &result,
		!success);
	if(!clean) fail(0x11f);
	if(injected) {
		static const char marker[] =
			"zero: production adapter VGA cleanup complete\n";
		(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
			sizeof(marker) - 1, 0, 0, 0, 0);
		return;
	}
	if(!success) return;
	static const char marker[] =
		"zero: production experimental VGA claim verified\n";
	(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)marker,
		sizeof(marker) - 1, 0, 0, 0, 0);
}
#endif

__attribute__((noreturn)) void init_main(
		const zero_experimental_construction_production_bootstrap_t *block,
		size_t size) {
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
	state->actor_loop = zero_experimental_registry_actor_loop;
	zero_experimental_registry_actor_init(&state->actor, block->boot_generation,
		block->root_resource_domain);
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
		.slot_count = ZERO_PRODUCTION_Q35_ACCEPTANCE ? 2 : 1,
		.restart_budget = 2,
		.base_backoff_ns = 0,
		.maximum_backoff_ns = 0,
		.stable_after_ns = UINT64_MAX,
		.enrollment_identity_seed = PROVIDER_ENROLLMENT_SEED,
		.nonce_seed = PROVIDER_NONCE_SEED,
	};
	if(supervisor_runtime_init(&state->supervisor, &config, &ops, state)
			!= SUPERVISOR_RUNTIME_OK) fail(4);
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
	state->com2_service = (void *)COM2_SERVICE_VADDR;
	memset(state->com2_service, 0, sizeof(*state->com2_service));
	int64_t device_catalog = zero_experimental_device_catalog_open();
	if(device_catalog < 0) fail(0xd1);
	state->device_catalog = (uint64_t)device_catalog;
	static const char device_catalog_ready[] =
		"zero: production experimental device catalog opened\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)device_catalog_ready,
			sizeof(device_catalog_ready) - 1, 0, 0, 0, 0)
			!= (int64_t)(sizeof(device_catalog_ready) - 1)) fail(0xd2);
	production_experimental_com2_supervised(state);
	production_experimental_vga_smoke(state);
#endif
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
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
	service_waitset_bind(state, PRODUCTION_SUPERVISOR_SLOT_COM2,
		state->com2_service->child.request_receive,
		state->com2_service->child.process);
	state->com2_service->endpoint_bound = true;
	state->com2_service->process_bound = true;
#endif
	static const char lifecycle[] = "zero: production lifecycle verified\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)lifecycle,
			sizeof(lifecycle) - 1, 0, 0, 0, 0)
			!= (int64_t)(sizeof(lifecycle) - 1)) fail(49);
	static const char ready[] = "zero: production init ready\n";
	if(zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)ready, sizeof(ready) - 1,
			0, 0, 0, 0) != (int64_t)(sizeof(ready) - 1)) fail(50);
	for(;;) {
		uint32_t progressed;
		if(zero_experimental_registry_actor_maintenance(&state->actor) != 0
				|| supervisor_runtime_poll(&state->supervisor, 1, &progressed)
					!= SUPERVISOR_RUNTIME_OK) fail(51);
#if ZERO_PRODUCTION_Q35_ACCEPTANCE
		if(state->supervisor.slots[PRODUCTION_SUPERVISOR_SLOT_COM2].state
				== SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED) {
			if(production_com2_activate(state)) progressed++;
		}
#endif
		if(progressed == 0) {
			if(supervisor_has_active_spawn(state))
				(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
			else service_waitset_block(state);
		}
	}
}
