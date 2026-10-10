#include <integration/smoke_supervisor.h>

#include <service/experimental/spawn.h>
#include <service/experimental/spawn_runtime.h>
#include <service/experimental/supervisor_backend.h>
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/construction_syscall.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/wait_syscall.h>
#include <zero/runtime.h>

#define SMOKE_SUPERVISOR_SERVICE_COOKIE UINT64_C(0x72696e6733736d6b)
#define SMOKE_CHILD_STACK_PAGES UINT64_C(4)
#define SMOKE_CHILD_STACK_BASE \
	(ZERO_USER_VADDR_MAX - SMOKE_CHILD_STACK_PAGES * ZERO_PAGE_SIZE)
#define SMOKE_SUPERVISOR_ERROR_STATUS UINT64_C(120)
#define SMOKE_SUPERVISOR_ABNORMAL_STATUS UINT64_C(121)

static_assert(SPAWN_LEDGER_CAPACITY <= SUPERVISOR_RUNTIME_MAX_HANDLES);

typedef struct smoke_supervisor_context {
	supervisor_runtime_t runtime;
	zero_experimental_supervisor_backend_t backend;
	spawn_transaction_t spawn_transaction;
	zero_spawn_context_t spawn_context;
	zero_experimental_native_image_t image;
	const void *payload;
	size_t payload_length;
	uint64_t child_domain;
	uint64_t now;
	bool spawn_begun;
} smoke_supervisor_context_t;

static void yield_thread(void) {
	(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
}

static int operation_error(const spawn_result_t *result) {
	return result->operation_error < 0 ? result->operation_error : -SYSCALL_EIO;
}

static int smoke_spawn(void *opaque,
		const supervisor_runtime_spawn_request_t *runtime_request,
		supervisor_runtime_spawn_result_t *out_result) {
	smoke_supervisor_context_t *context = opaque;
	if(!context || !runtime_request || !out_result || context->spawn_begun
			|| runtime_request->token.slot != 0
			|| runtime_request->service_cookie != SMOKE_SUPERVISOR_SERVICE_COOKIE)
		return -SYSCALL_EINVAL;
	context->spawn_begun = true;
	*out_result = (supervisor_runtime_spawn_result_t) {0};
	if(integration_smoke_supervisor_build_image(context->payload,
			context->payload_length, &context->image) != 0)
		return -SYSCALL_EINVAL;

	context->spawn_context = (zero_spawn_context_t) {
		.resource_domain = context->child_domain,
		.process_rights
			= ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
		.process_capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.thread_rights
			= ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
			| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER
			| CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
		.thread_capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
		.loader_staging_address = INTEGRATION_SMOKE_LOADER_STAGING_VADDR,
	};
	spawn_cap_install_t domain_install = {
		.source_handle = context->child_domain,
		.rights
			= ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS
			| CAP_RIGHT_CLOSE,
		.operation = SPAWN_CAP_DERIVE,
		.expected_object_type = SPAWN_OBJECT_RESOURCE_DOMAIN,
		.source = SPAWN_CAP_SOURCE_HANDLE,
		.bootstrap_tag = sizeof(uint64_t),
	};
	/* offset 8由spawn transaction填写child本地domain handle，payload不猜slot编号。 */
	uint64_t bootstrap[2] = {0};
	spawn_request_t request = {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = runtime_request->contract_identity.supervisor_incarnation,
			.issuer_identity = runtime_request->contract_identity.issuer_identity,
			.package_digest = { 0x61, 0x62, 0x63, 0x64 },
		},
		.image_bytes = context->payload,
		.image_size = context->payload_length,
		.image = &context->image,
		.audit_cookie = INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE,
		.stack_address = SMOKE_CHILD_STACK_BASE,
		.stack_size = SMOKE_CHILD_STACK_PAGES * ZERO_PAGE_SIZE,
		.stack_pointer = ZERO_USER_VADDR_MAX - 16,
		.bootstrap_address = INTEGRATION_SMOKE_CHILD_BOOTSTRAP_VADDR,
		.bootstrap_bytes = &bootstrap,
		.bootstrap_size = sizeof(bootstrap),
		.cap_installs = &domain_install,
		.cap_install_count = 1,
	};
	spawn_transaction_init(&context->spawn_transaction);
	spawn_result_t result = {0};
	spawn_status_t status = spawn_transaction_run(&context->spawn_transaction,
		&request, &zero_spawn_syscall_ops, &context->spawn_context, &result);
	if(status == SPAWN_ROLLBACK_ERROR) {
		while(spawn_transaction_cleanup_local(&context->spawn_transaction,
				&zero_spawn_syscall_ops, &context->spawn_context) != SPAWN_OK)
			yield_thread();
		return operation_error(&result);
	}
	if(status == SPAWN_OK || status == SPAWN_POST_START_ERROR) {
		if(integration_smoke_supervisor_export_spawn_result(&result,
				out_result) != 0)
			return -SYSCALL_EIO;
		out_result->contract_identity = runtime_request->contract_identity;
		out_result->contract_identity.target_process_identity =
			out_result->process_identity;
		return status == SPAWN_OK ? SUPERVISOR_RUNTIME_OP_COMPLETE
			: operation_error(&result);
	}
	return operation_error(&result);
}

static int smoke_wait_poll(void *opaque, uint64_t process_handle,
		supervisor_runtime_token_t token, uint64_t wait_generation,
		supervisor_exit_record_t *out_record) {
	smoke_supervisor_context_t *context = opaque;
	return zero_experimental_supervisor_process_wait_poll(&context->backend,
		process_handle, token, wait_generation, out_record);
}

static int smoke_terminate(void *opaque, uint64_t process_handle) {
	(void)opaque;
	return (int)zero_experimental_construction_process_terminate(process_handle,
		SMOKE_SUPERVISOR_ERROR_STATUS);
}

static int smoke_provider_dead(void *opaque, uint64_t enrollment_identity,
		uint32_t reason) {
	(void)opaque;
	(void)enrollment_identity;
	(void)reason;
	return 0;
}

static int smoke_service_reconcile(void *opaque,
		const supervisor_runtime_reconcile_request_t *request) {
	(void)opaque;
	(void)request;
	return SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static int smoke_unenroll(void *opaque, uint64_t enrollment_identity) {
	(void)opaque;
	(void)enrollment_identity;
	return 0;
}

static int smoke_close(void *opaque, uint64_t handle) {
	smoke_supervisor_context_t *context = opaque;
	int error = zero_spawn_syscall_ops.local_close(&context->spawn_context,
		SPAWN_RESOURCE_PROCESS, handle);
	return integration_smoke_supervisor_close_complete(error) ? 0 : error;
}

static bool terminal_process_error(int error) {
	return error == 0 || error == -SYSCALL_EALREADY || (error == -SYSCALL_EOBJCLOSED || error == -SYSCALL_EPEERDEAD)
		|| error == -SYSCALL_EKEYREVOKED;
}

static bool terminal_close_error(int error) {
	return integration_smoke_supervisor_close_complete(error);
}

static void smoke_orphan(void *opaque,
		const supervisor_runtime_spawn_result_t *result) {
	smoke_supervisor_context_t *context = opaque;
	bool terminate_complete = false;
	for(;;) {
		if(!terminate_complete) {
			int error = smoke_terminate(context, result->process_handle);
			terminate_complete = terminal_process_error(error);
		}
		if(terminate_complete) {
			zero_experimental_wait_process_wait_descriptor_t wait = {
				.size = sizeof(wait),
				.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
				.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK,
			};
			int error = (int)zero_experimental_wait_process_wait(
				result->process_handle, &wait);
			if(terminal_process_error(error)) break;
		}
		yield_thread();
	}
	for(uint32_t i = 0; i < result->handle_count; i++) {
		if(result->handles[i] == 0) continue;
		while(!terminal_close_error(smoke_close(context, result->handles[i])))
			yield_thread();
	}
	while(!terminal_close_error(smoke_close(context, result->process_handle)))
		yield_thread();
}

static uint64_t smoke_now(void *opaque) {
	smoke_supervisor_context_t *context = opaque;
	return ++context->now;
}

__attribute__((noreturn)) void ring3_smoke_supervisor_main(
		const void *payload, size_t payload_length) {
	smoke_supervisor_context_t context;
	memset(&context, 0, sizeof(context));
#ifdef ZERO_EXTERNAL_SMOKE_SUPERVISOR
	/* 外部fixture的三个word：payload地址、长度、当前namespace的domain handle。 */
	if(!payload || payload_length != 3 * sizeof(uint64_t))
		process_exit(SMOKE_SUPERVISOR_ERROR_STATUS);
	const uint64_t *bootstrap = payload;
	context.payload = (const void *)bootstrap[0];
	context.payload_length = bootstrap[1];
	context.child_domain = bootstrap[2];
#else
	context.payload = payload;
	context.payload_length = payload_length;
	context.child_domain = INTEGRATION_SMOKE_DOMAIN_HANDLE;
#endif
	zero_experimental_supervisor_backend_init(&context.backend, NULL, NULL);
	supervisor_runtime_ops_t ops = {
		.spawn = smoke_spawn,
		.process_wait_poll = smoke_wait_poll,
		.process_terminate = smoke_terminate,
		.registry_provider_dead = smoke_provider_dead,
		.service_reconcile = smoke_service_reconcile,
		.registry_unenroll = smoke_unenroll,
		.close_handle = smoke_close,
		.orphan_reconcile = smoke_orphan,
		.monotonic_now_ns = smoke_now,
	};
	supervisor_runtime_config_t config = {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = 1,
			.issuer_identity = 0x3101,
			.package_digest = { 0x61, 0x62, 0x63, 0x64 },
		},
		.slot_count = 1,
		.restart_budget = 0,
		.base_backoff_ns = 0,
		.maximum_backoff_ns = 0,
		.stable_after_ns = UINT64_MAX,
	};
	supervisor_runtime_token_t token;
	if(supervisor_runtime_init(&context.runtime, &config, &ops, &context)
			!= SUPERVISOR_RUNTIME_OK
			|| supervisor_runtime_start(&context.runtime, 0,
				SMOKE_SUPERVISOR_SERVICE_COOKIE, &token)
				!= SUPERVISOR_RUNTIME_OK)
		process_exit(SMOKE_SUPERVISOR_ERROR_STATUS);

	supervisor_exit_record_t saved_exit = {0};
	bool exit_saved = false;
	bool failed = false;
	for(;;) {
		if(supervisor_runtime_poll(&context.runtime, 1, NULL)
				!= SUPERVISOR_RUNTIME_OK)
			process_exit(SMOKE_SUPERVISOR_ERROR_STATUS);
		supervisor_runtime_slot_t *slot = &context.runtime.slots[0];
		if(slot->occupied && slot->state == SUPERVISOR_RUNTIME_RECONCILING
				&& !exit_saved) {
			saved_exit = slot->exit_record;
			exit_saved = true;
			if(supervisor_runtime_stop(&context.runtime, token)
					!= SUPERVISOR_RUNTIME_OK)
				process_exit(SMOKE_SUPERVISOR_ERROR_STATUS);
		}
		if(slot->occupied && slot->state == SUPERVISOR_RUNTIME_FAILED) {
			failed = true;
			if(supervisor_runtime_stop(&context.runtime, token)
					!= SUPERVISOR_RUNTIME_OK)
				process_exit(SMOKE_SUPERVISOR_ERROR_STATUS);
		}
		if(!slot->occupied && slot->state == SUPERVISOR_RUNTIME_STOPPED) break;
		yield_thread();
	}
	if(failed || !exit_saved) process_exit(SMOKE_SUPERVISOR_ERROR_STATUS);
	int64_t status;
	if(integration_smoke_supervisor_exit_status(&saved_exit, &status) != 0)
		process_exit(SMOKE_SUPERVISOR_ABNORMAL_STATUS);
	process_exit((uint64_t)status);
}
