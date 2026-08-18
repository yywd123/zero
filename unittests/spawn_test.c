#include <string.h>

#include <service/experimental/spawn.h>
#include <zero/abi.h>
#include <zero/experimental/construction.h>

#include "test.h"

typedef struct spawn_fake_handle {
	spawn_resource_type_t type;
	bool live;
} spawn_fake_handle_t;

typedef struct spawn_fake {
	spawn_fake_handle_t handles[32];
	uint64_t next_handle;
	spawn_stage_t fail_stage;
	uint32_t fail_segment;
	uint32_t segment_calls;
	uint32_t child_segments;
	bool child_stack;
	bool child_bootstrap;
	uint8_t bootstrap[64];
	bool bootstrap_finalized;
	bool fail_bootstrap_finalize;
	bool child_thread;
	uint32_t child_capabilities;
	uint64_t process_identity;
	bool inspected_before_start;
	bool process_exists;
	bool process_active;
	bool process_terminated;
	bool process_waited;
	bool child_ran;
	bool fail_close_once;
	bool fail_terminate_once;
	uint32_t fail_unmap_count;
	bool segment_unmap_pending;
	uint32_t wait_calls;
	uint32_t branch_prepares;
	uint32_t branch_commits;
	uint32_t branch_rollbacks;
	uint32_t branch_revoke_attempts;
	uint32_t branch_close_attempts;
	bool fail_branch_revoke_once;
	bool fail_branch_close_once;
	bool target_capability_live;
	bool prepare_start_called;
	bool fail_prepare_start;
	uint32_t prepare_start_pending_count;
	uint32_t process_wait_pending_count;
	uint32_t operation_calls;
	bool prepare_resource_live;
	bool fail_prepare_abort_once;
	bool fail_prepare_commit_once;
	uint32_t prepare_abort_calls;
	uint32_t prepare_commit_calls;
} spawn_fake_t;

static uint64_t fake_handle(spawn_fake_t *fake, spawn_resource_type_t type) {
	uint64_t handle = ++fake->next_handle;
	fake->handles[handle].type = type;
	fake->handles[handle].live = true;
	return handle;
}

static int fake_process_create(void *opaque, uint64_t audit_cookie,
		uint64_t *out) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(audit_cookie != 0x55 || fake->fail_stage == SPAWN_STAGE_PROCESS)
		return -10;
	fake->process_exists = true;
	*out = fake_handle(fake, SPAWN_RESOURCE_PROCESS);
	return 0;
}

static int fake_segment_create(void *opaque, uint64_t process,
		const void *bytes, size_t size,
		const zero_experimental_native_image_segment_t *segment, uint64_t *out) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	uint32_t index = fake->segment_calls++;
	if(!process || !bytes || size == 0 || !segment) return -11;
	if(fake->fail_stage == SPAWN_STAGE_SEGMENT
			&& index == fake->fail_segment) return -12;
	fake->child_segments++;
	*out = fake_handle(fake, SPAWN_RESOURCE_SEGMENT);
	if(fake->fail_unmap_count != 0 && index == fake->fail_segment) {
		fake->segment_unmap_pending = true;
		return -24;
	}
	return 0;
}

static int fake_stack_create(void *opaque, uint64_t process, uint64_t address,
		uint64_t size, uint64_t *out) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!process || !address || !size || fake->fail_stage == SPAWN_STAGE_STACK)
		return -13;
	fake->child_stack = true;
	*out = fake_handle(fake, SPAWN_RESOURCE_STACK);
	return 0;
}

static int fake_bootstrap_create(void *opaque, uint64_t process,
		uint64_t address, const void *bytes, size_t size, uint64_t *out) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!process || !address || !bytes || !size
			|| fake->fail_stage == SPAWN_STAGE_BOOTSTRAP) return -14;
	fake->child_bootstrap = true;
	memcpy(fake->bootstrap, bytes, size);
	*out = fake_handle(fake, SPAWN_RESOURCE_BOOTSTRAP);
	return 0;
}

static int fake_bootstrap_patch(void *opaque, uint64_t local_handle,
		size_t offset, uint64_t value) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!local_handle || fake->process_active || offset > sizeof(fake->bootstrap)
			|| sizeof(fake->bootstrap) - offset < sizeof(value)) return -29;
	memcpy(fake->bootstrap + offset, &value, sizeof(value));
	return 0;
}

static int fake_bootstrap_finalize(void *opaque, uint64_t process,
		uint64_t local_handle, uint64_t address, size_t size) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!process || !local_handle || !address || !size || fake->process_active)
		return -30;
	if(fake->fail_bootstrap_finalize) return -37;
	fake->bootstrap_finalized = true;
	return 0;
}

static int fake_thread_create(void *opaque, uint64_t process, uint64_t entry,
		uint64_t stack_pointer, uint64_t stack_address, uint64_t stack_size,
		uint64_t bootstrap_address, size_t bootstrap_size, uint64_t fs_base,
		uint64_t *out) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	(void)fs_base;
	if(!process || !entry || !stack_pointer || !stack_address || !stack_size
			|| !bootstrap_address || !bootstrap_size
			|| fake->fail_stage == SPAWN_STAGE_THREAD) return -15;
	fake->child_thread = true;
	*out = fake_handle(fake, SPAWN_RESOURCE_THREAD);
	return 0;
}

static int fake_cap_install_prepare(void *opaque, uint64_t process,
		uint64_t thread, const spawn_cap_install_t *install,
		uint64_t *out_branch, uint64_t *out) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!process || !thread || !install || !out_branch || !out
			|| fake->process_active)
		return -21;
	uint64_t expected_source = install->source == SPAWN_CAP_SOURCE_PROCESS_SELF
		? process : install->source == SPAWN_CAP_SOURCE_THREAD_SELF
		? thread : install->source_handle;
	if(expected_source == 0 || install->operation != SPAWN_CAP_DERIVE
			|| !(install->capability_flags & CAP_ENTRY_REVOCABLE)) return -22;
	fake->branch_prepares++;
	fake->target_capability_live = true;
	*out_branch = fake_handle(fake, SPAWN_RESOURCE_CAP_BRANCH);
	fake->child_capabilities++;
	*out = 100 + fake->child_capabilities;
	return 0;
}

static int fake_cap_branch_commit(void *opaque, uint64_t branch) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(branch >= TEST_ARRAY_SIZE(fake->handles)
			|| fake->handles[branch].type != SPAWN_RESOURCE_CAP_BRANCH
			|| !fake->handles[branch].live) return -25;
	fake->handles[branch].live = false;
	fake->branch_commits++;
	return 0;
}

static int fake_cap_branch_rollback(void *opaque, uint64_t branch,
		bool *revoke_complete) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(branch >= TEST_ARRAY_SIZE(fake->handles)
			|| fake->handles[branch].type != SPAWN_RESOURCE_CAP_BRANCH
			|| !fake->handles[branch].live || !revoke_complete) return -26;
	if(!*revoke_complete) {
		fake->branch_revoke_attempts++;
		if(fake->fail_branch_revoke_once) {
			fake->fail_branch_revoke_once = false;
			return -31;
		}
		fake->target_capability_live = false;
		fake->child_capabilities = 0;
		*revoke_complete = true;
	}
	fake->branch_close_attempts++;
	if(fake->fail_branch_close_once) {
		fake->fail_branch_close_once = false;
		return -32;
	}
	fake->handles[branch].live = false;
	fake->branch_rollbacks++;
	return 0;
}

static int fake_process_inspect(void *opaque, uint64_t process,
		uint64_t *out_identity) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!process || !out_identity || fake->process_active) return -23;
	fake->process_identity = 0x12340000 + process;
	fake->inspected_before_start = true;
	*out_identity = fake->process_identity;
	return 0;
}

static int fake_thread_start(void *opaque, uint64_t thread) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!thread || fake->fail_stage == SPAWN_STAGE_START) return -16;
	fake->process_active = true;
	fake->child_ran = true;
	return 0;
}

static int fake_process_terminate(void *opaque, uint64_t process) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!process) return -17;
	if(fake->fail_terminate_once) {
		fake->fail_terminate_once = false;
		return -27;
	}
	fake->process_terminated = true;
	fake->process_active = false;
	fake->child_segments = 0;
	fake->child_stack = false;
	fake->child_bootstrap = false;
	fake->child_thread = false;
	fake->child_capabilities = 0;
	return 0;
}

static int fake_process_wait(void *opaque, uint64_t process) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	fake->wait_calls++;
	if(!process || !fake->process_terminated) return -18;
	if(fake->process_wait_pending_count != 0) {
		fake->process_wait_pending_count--;
		return SPAWN_OPERATION_PENDING;
	}
	fake->process_waited = true;
	fake->process_exists = false;
	return 0;
}

static int fake_local_close(void *opaque, spawn_resource_type_t type,
		uint64_t handle) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(handle >= TEST_ARRAY_SIZE(fake->handles) || !fake->handles[handle].live
			|| fake->handles[handle].type != type) return -19;
	if(type == SPAWN_RESOURCE_SEGMENT && fake->segment_unmap_pending) {
		if(fake->fail_unmap_count != 0) {
			fake->fail_unmap_count--;
			return -28;
		}
		fake->segment_unmap_pending = false;
	}
	if(fake->fail_close_once) {
		fake->fail_close_once = false;
		return -20;
	}
	fake->handles[handle].live = false;
	return 0;
}

static const spawn_ops_t fake_ops = {
	.process_create = fake_process_create,
	.segment_create = fake_segment_create,
	.stack_create = fake_stack_create,
	.bootstrap_create = fake_bootstrap_create,
	.bootstrap_patch = fake_bootstrap_patch,
	.bootstrap_finalize = fake_bootstrap_finalize,
	.thread_create = fake_thread_create,
	.cap_install_prepare = fake_cap_install_prepare,
	.cap_branch_commit = fake_cap_branch_commit,
	.cap_branch_rollback = fake_cap_branch_rollback,
	.process_inspect = fake_process_inspect,
	.thread_start = fake_thread_start,
	.process_terminate = fake_process_terminate,
	.process_wait = fake_process_wait,
	.local_close = fake_local_close,
};

static int fake_prepare_start(void *opaque, uint64_t process,
		uint64_t process_identity) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	if(!process || process_identity != fake->process_identity
			|| fake->process_active || !fake->inspected_before_start
			|| fake->branch_prepares != 0) return -33;
	fake->prepare_start_called = true;
	fake->prepare_resource_live = true;
	if(fake->prepare_start_pending_count != 0) {
		fake->prepare_start_pending_count--;
		return SPAWN_OPERATION_PENDING;
	}
	return fake->fail_prepare_start ? -34 : 0;
}

static int fake_prepare_start_abort(void *opaque) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	fake->prepare_abort_calls++;
	if(fake->fail_prepare_abort_once) {
		fake->fail_prepare_abort_once = false;
		return -35;
	}
	fake->prepare_resource_live = false;
	return 0;
}

static int fake_prepare_start_commit(void *opaque) {
	spawn_fake_t *fake = opaque;
	fake->operation_calls++;
	fake->prepare_commit_calls++;
	if(fake->fail_prepare_commit_once) {
		fake->fail_prepare_commit_once = false;
		return -36;
	}
	return 0;
}

static void fake_prepare_contract(spawn_request_t *request) {
	request->prepare_start = fake_prepare_start;
	request->prepare_start_abort = fake_prepare_start_abort;
	request->prepare_start_commit = fake_prepare_start_commit;
}

static spawn_request_t fake_request(zero_experimental_native_image_t *image,
		uint8_t image_bytes[32], uint8_t bootstrap[64]) {
	*image = (zero_experimental_native_image_t) {
		.entry_point = 0x100010,
		.segment_count = 2,
		.segments = {
			{ .virtual_address = 0x100000, .memory_size = 0x1000,
				.data_offset = 0, .data_size = 16,
				.protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX },
			{ .virtual_address = 0x200000, .memory_size = 0x1000,
				.data_offset = 16, .data_size = 16,
				.protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RW },
		},
	};
	memset(image_bytes, 0x5a, 32);
	memset(bootstrap, 0xa5, 64);
	return (spawn_request_t) {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = 1,
			.issuer_identity = 0x2222,
			.package_digest = { 0x51, 0x52, 0x53, 0x54 },
		},
		.image_bytes = image_bytes,
		.image_size = 32,
		.image = image,
		.audit_cookie = 0x55,
		.stack_address = 0x700000,
		.stack_size = 0x4000,
		.stack_pointer = 0x704000,
		.bootstrap_address = 0x600000,
		.bootstrap_bytes = bootstrap,
		.bootstrap_size = 64,
	};
}

static bool no_live_handles(const spawn_fake_t *fake) {
	for(size_t i = 0; i < TEST_ARRAY_SIZE(fake->handles); i++)
		if(fake->handles[i].live) return false;
	return true;
}

static const spawn_ledger_entry_t *branch_ledger_entry(
		const spawn_transaction_t *transaction) {
	for(uint32_t i = 0; i < transaction->ledger_count; i++)
		if(transaction->ledger[i].type == SPAWN_RESOURCE_CAP_BRANCH)
			return &transaction->ledger[i];
	return NULL;
}

static bool fault_rollback_test(void) {
	const spawn_stage_t stages[] = {
		SPAWN_STAGE_PROCESS, SPAWN_STAGE_SEGMENT,
		SPAWN_STAGE_STACK, SPAWN_STAGE_BOOTSTRAP,
		SPAWN_STAGE_THREAD, SPAWN_STAGE_START,
	};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(stages); i++) {
		zero_experimental_native_image_t image;
		uint8_t bytes[32], bootstrap[64];
		spawn_request_t request = fake_request(&image, bytes, bootstrap);
		spawn_fake_t fake = { .fail_stage = stages[i], .fail_segment = 1 };
		spawn_transaction_t transaction;
		spawn_transaction_init(&transaction);
		spawn_result_t result;
		TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
			&fake, &result) == SPAWN_BACKEND_ERROR);
		TEST_CHECK(result.failure_stage == stages[i] && !result.started
			&& !fake.child_ran && no_live_handles(&fake));
		if(stages[i] == SPAWN_STAGE_PROCESS) {
			TEST_CHECK(!fake.process_terminated && !fake.process_waited);
		} else {
			TEST_CHECK(fake.process_terminated && fake.process_waited
				&& !fake.process_exists && fake.child_segments == 0
				&& !fake.child_stack && !fake.child_bootstrap
				&& !fake.child_thread);
		}
	}
	return true;
}

static bool success_and_post_start_test(void) {
	zero_experimental_native_image_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_fake_t fake = {0};
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result;
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_OK);
	TEST_CHECK(result.started && result.process_handle != 0 && fake.child_ran
		&& fake.process_active && !fake.process_terminated
		&& fake.child_segments == 2 && fake.child_stack
		&& fake.child_bootstrap && fake.child_thread
		&& result.process_identity == fake.process_identity
		&& fake.inspected_before_start);
	for(size_t i = 1; i < TEST_ARRAY_SIZE(fake.handles); i++)
		TEST_CHECK(fake.handles[i].live
			== (fake.handles[i].type == SPAWN_RESOURCE_PROCESS));
	spawn_result_mark_post_start_failure(&result, -30);
	TEST_CHECK(result.post_start_failure
		&& result.failure_stage == SPAWN_STAGE_POST_START
		&& fake.process_active && !fake.process_terminated);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0
		&& result.process_handle == 0 && no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake = (spawn_fake_t) { .fail_close_once = true };
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_POST_START_ERROR);
	TEST_CHECK(result.started && result.post_start_failure && fake.process_active
		&& !fake.process_terminated && result.cleanup_handle_count == 1
		&& result.cleanup_handles[0] != 0);
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_OK);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0
		&& no_live_handles(&fake));
	return true;
}

static bool cap_policy_test(void) {
	zero_experimental_native_image_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_cap_install_t install = {
		.source_handle = 7,
		.rights = CAP_RIGHT_CLOSE,
		.operation = SPAWN_CAP_MOVE,
		.source = SPAWN_CAP_SOURCE_HANDLE,
	};
	request.cap_installs = &install;
	request.cap_install_count = 1;
	spawn_fake_t fake = {0};
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result;
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_MOVE_REJECTED && !fake.process_exists);
	install.operation = SPAWN_CAP_DERIVE;
	install.source = SPAWN_CAP_SOURCE_PROCESS_SELF;
	install.source_handle = 0;
	install.rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
		| CAP_RIGHT_CLOSE;
	install.capability_flags = CAP_ENTRY_REVOCABLE;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_OK && fake.process_exists
		&& fake.child_capabilities == 1 && result.installed_capability_count == 1
		&& result.installed_capabilities[0] == 101
		&& fake.branch_prepares == 1 && fake.branch_commits == 1
		&& fake.branch_rollbacks == 0 && fake.target_capability_live);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);
	request = fake_request(&image, bytes, bootstrap);
	spawn_cap_install_t installs[2] = {
		{ .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
			.capability_flags = CAP_ENTRY_REVOCABLE,
			.operation = SPAWN_CAP_DERIVE,
			.source = SPAWN_CAP_SOURCE_PROCESS_SELF },
		{ .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT,
			.capability_flags = CAP_ENTRY_REVOCABLE,
			.operation = SPAWN_CAP_DERIVE,
			.source = SPAWN_CAP_SOURCE_THREAD_SELF },
	};
	request.cap_installs = installs;
	request.cap_install_count = TEST_ARRAY_SIZE(installs);
	fake = (spawn_fake_t) {0};
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_OK && fake.child_capabilities == 2
		&& result.installed_capability_count == 2);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);
	request = fake_request(&image, bytes, bootstrap);
	install = (spawn_cap_install_t) {
		.rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.operation = SPAWN_CAP_DERIVE,
		.source = SPAWN_CAP_SOURCE_PROCESS_SELF,
		.expected_object_type = SPAWN_OBJECT_PROCESS,
	};
	request.cap_installs = &install;
	request.cap_install_count = 1;
	fake = (spawn_fake_t) { .fail_stage = SPAWN_STAGE_START };
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_BACKEND_ERROR
		&& fake.branch_prepares == 1 && fake.branch_rollbacks == 1
		&& fake.branch_revoke_attempts == 1 && fake.branch_close_attempts == 1
		&& fake.branch_commits == 0 && !fake.target_capability_live
		&& no_live_handles(&fake));
	install.expected_object_type = SPAWN_OBJECT_THREAD;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_INVALID_ARGUMENT);
	install.source = SPAWN_CAP_SOURCE_HANDLE;
	install.source_handle = 7;
	install.rights = CAP_RIGHT_CLOSE;
	install.expected_object_type = SPAWN_OBJECT_MEMORY;
	fake = (spawn_fake_t) {0};
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_OK);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);
	install.source = SPAWN_CAP_SOURCE_PROCESS_SELF;
	install.source_handle = 0;
	install.rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT;
	install.expected_object_type = SPAWN_OBJECT_PROCESS;
	install.bootstrap_tag = 8;
	fake = (spawn_fake_t) {0};
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_OK
		&& *(uint64_t *)(fake.bootstrap + 8) == 101
		&& fake.bootstrap_finalized);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);
	install.bootstrap_tag = 60;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_INVALID_ARGUMENT);
	return true;
}

static bool prepare_start_test(void) {
	zero_experimental_native_image_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_cap_install_t install = {
		.rights = CAP_RIGHT_CLOSE,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.operation = SPAWN_CAP_DERIVE,
		.expected_object_type = SPAWN_OBJECT_MEMORY,
	};
	request.cap_installs = &install;
	request.cap_install_count = 1;
	fake_prepare_contract(&request);
	spawn_fake_t fake = {0};
	request.prepare_start_context = &fake;
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result;
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_BACKEND_ERROR
		&& fake.prepare_start_called && result.failure_stage
			== SPAWN_STAGE_BOOTSTRAP && fake.prepare_abort_calls == 1
		&& !fake.prepare_resource_live && no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	request.cap_installs = &install;
	request.cap_install_count = 1;
	fake_prepare_contract(&request);
	fake = (spawn_fake_t) {0};
	request.prepare_start_context = &fake;
	install.source_handle = 7;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_OK && fake.prepare_start_called
		&& fake.branch_prepares == 1 && fake.process_active
		&& fake.prepare_commit_calls == 1 && fake.prepare_abort_calls == 0
		&& fake.prepare_resource_live);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);

	request = fake_request(&image, bytes, bootstrap);
	fake_prepare_contract(&request);
	fake = (spawn_fake_t) { .fail_prepare_start = true };
	request.prepare_start_context = &fake;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_BACKEND_ERROR
		&& fake.prepare_start_called && !fake.process_active
		&& fake.process_terminated && fake.process_waited
		&& fake.prepare_abort_calls == 1 && !fake.prepare_resource_live
		&& result.operation_error == -34 && no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake_prepare_contract(&request);
	fake = (spawn_fake_t) {
		.fail_prepare_start = true,
		.fail_prepare_abort_once = true,
	};
	request.prepare_start_context = &fake;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_ROLLBACK_ERROR
		&& result.operation_error == -34 && result.rollback_error == -35
		&& fake.prepare_resource_live && fake.prepare_abort_calls == 1);
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_OK && fake.prepare_abort_calls == 2
		&& !fake.prepare_resource_live && no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake_prepare_contract(&request);
	fake = (spawn_fake_t) { .fail_bootstrap_finalize = true };
	request.prepare_start_context = &fake;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_BACKEND_ERROR
		&& result.failure_stage == SPAWN_STAGE_BOOTSTRAP
		&& result.operation_error == -37 && fake.prepare_start_called
		&& fake.prepare_abort_calls == 1 && fake.prepare_commit_calls == 0
		&& !fake.prepare_resource_live && !fake.child_ran
		&& fake.process_terminated && fake.process_waited
		&& no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake_prepare_contract(&request);
	fake = (spawn_fake_t) { .fail_stage = SPAWN_STAGE_START };
	request.prepare_start_context = &fake;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_BACKEND_ERROR
		&& result.failure_stage == SPAWN_STAGE_START
		&& result.operation_error == -16 && fake.prepare_start_called
		&& fake.bootstrap_finalized && fake.prepare_abort_calls == 1
		&& fake.prepare_commit_calls == 0 && !fake.prepare_resource_live
		&& !fake.child_ran && fake.process_terminated && fake.process_waited
		&& no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake_prepare_contract(&request);
	fake = (spawn_fake_t) { .fail_prepare_commit_once = true };
	request.prepare_start_context = &fake;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_POST_START_ERROR
		&& result.operation_error == -36 && fake.prepare_commit_calls == 1
		&& fake.process_active);
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_OK && fake.prepare_commit_calls == 2);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);
	return true;
}

static bool retryable_rollback_test(void) {
	zero_experimental_native_image_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_fake_t fake = {
		.fail_stage = SPAWN_STAGE_START,
		.fail_terminate_once = true,
	};
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result;
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_ROLLBACK_ERROR
		&& result.rollback_error == -27 && fake.wait_calls == 0
		&& fake.handles[transaction.process_handle].live);
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_OK && fake.wait_calls == 1 && fake.process_waited
		&& no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake = (spawn_fake_t) { .fail_unmap_count = 2, .fail_segment = 0 };
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_ROLLBACK_ERROR
		&& fake.segment_unmap_pending && !no_live_handles(&fake));
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_ROLLBACK_ERROR && fake.segment_unmap_pending);
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_OK && !fake.segment_unmap_pending
		&& no_live_handles(&fake));

	spawn_cap_install_t install = {
		.rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.operation = SPAWN_CAP_DERIVE,
		.source = SPAWN_CAP_SOURCE_PROCESS_SELF,
		.expected_object_type = SPAWN_OBJECT_PROCESS,
	};
	request = fake_request(&image, bytes, bootstrap);
	request.cap_installs = &install;
	request.cap_install_count = 1;
	fake = (spawn_fake_t) {
		.fail_stage = SPAWN_STAGE_START,
		.fail_branch_revoke_once = true,
	};
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_ROLLBACK_ERROR
		&& result.rollback_error == -31 && fake.branch_revoke_attempts == 1
		&& fake.branch_close_attempts == 0 && fake.target_capability_live
		&& !no_live_handles(&fake));
	const spawn_ledger_entry_t *branch_entry = branch_ledger_entry(&transaction);
	TEST_CHECK(branch_entry && branch_entry->occupied
		&& !branch_entry->rollback_revoke_complete);
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_OK && fake.branch_revoke_attempts == 2
		&& fake.branch_close_attempts == 1 && fake.branch_rollbacks == 1
		&& !fake.target_capability_live && no_live_handles(&fake));

	fake = (spawn_fake_t) {
		.fail_stage = SPAWN_STAGE_START,
		.fail_branch_close_once = true,
	};
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_ROLLBACK_ERROR
		&& result.rollback_error == -32 && fake.branch_revoke_attempts == 1
		&& fake.branch_close_attempts == 1 && !fake.target_capability_live
		&& !no_live_handles(&fake));
	branch_entry = branch_ledger_entry(&transaction);
	TEST_CHECK(branch_entry && branch_entry->occupied
		&& branch_entry->rollback_revoke_complete);
	TEST_CHECK(spawn_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_OK && fake.branch_revoke_attempts == 1
		&& fake.branch_close_attempts == 2 && fake.branch_rollbacks == 1
		&& no_live_handles(&fake));
	return true;
}

static bool reentrant_transaction_test(void) {
	zero_experimental_native_image_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_fake_t fake = {0};
	spawn_transaction_t transaction;
	spawn_transaction_init(&transaction);
	spawn_result_t result;
	TEST_CHECK(spawn_transaction_begin(&transaction, &request, &fake_ops,
		&fake) == SPAWN_IN_PROGRESS);
	spawn_status_t status = SPAWN_IN_PROGRESS;
	while(status == SPAWN_IN_PROGRESS) {
		uint32_t before = fake.operation_calls;
		status = spawn_transaction_step(&transaction, &result);
		TEST_CHECK(fake.operation_calls - before <= 1);
	}
	TEST_CHECK(status == SPAWN_OK && result.started && fake.child_ran
		&& fake.segment_calls == 2);
	TEST_CHECK(spawn_transaction_step(&transaction, &result) == SPAWN_BAD_STATE);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);

	request = fake_request(&image, bytes, bootstrap);
	spawn_cap_install_t install = {
		.rights = CAP_RIGHT_CLOSE,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.operation = SPAWN_CAP_DERIVE,
		.expected_object_type = SPAWN_OBJECT_MEMORY,
	};
	request.cap_installs = &install;
	request.cap_install_count = 1;
	fake_prepare_contract(&request);
	fake = (spawn_fake_t) { .prepare_start_pending_count = 2 };
	request.prepare_start_context = &fake;
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_begin(&transaction, &request, &fake_ops,
		&fake) == SPAWN_IN_PROGRESS);
	while(transaction.state != SPAWN_TRANSACTION_PREPARE_START)
		TEST_CHECK(spawn_transaction_step(&transaction, &result)
			== SPAWN_IN_PROGRESS);
	for(uint32_t i = 0; i < 2; i++) {
		uint32_t before = fake.operation_calls;
		TEST_CHECK(spawn_transaction_step(&transaction, &result)
			== SPAWN_IN_PROGRESS && transaction.state
				== SPAWN_TRANSACTION_PREPARE_START
			&& fake.operation_calls == before + 1 && fake.branch_prepares == 0);
	}
	install.source_handle = 7;
	do status = spawn_transaction_step(&transaction, &result);
	while(status == SPAWN_IN_PROGRESS);
	TEST_CHECK(status == SPAWN_OK && fake.prepare_commit_calls == 1
		&& fake.branch_prepares == 1);
	TEST_CHECK(spawn_result_close_process(&result, &fake_ops, &fake) == 0);

	request = fake_request(&image, bytes, bootstrap);
	fake = (spawn_fake_t) {
		.fail_stage = SPAWN_STAGE_START,
		.process_wait_pending_count = 2,
	};
	spawn_transaction_init(&transaction);
	TEST_CHECK(spawn_transaction_begin(&transaction, &request, &fake_ops,
		&fake) == SPAWN_IN_PROGRESS);
	do status = spawn_transaction_step(&transaction, &result);
	while(status == SPAWN_IN_PROGRESS);
	TEST_CHECK(status == SPAWN_BACKEND_ERROR && fake.wait_calls == 3
		&& fake.process_waited && no_live_handles(&fake));
	return true;
}

bool spawn_test(void) {
	return fault_rollback_test() && success_and_post_start_test()
		&& cap_policy_test() && prepare_start_test() && retryable_rollback_test()
		&& reentrant_transaction_test();
}
