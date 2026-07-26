#include <string.h>

#include <service/spawn_v1.h>
#include <zero/abi.h>

#include "test.h"

typedef struct spawn_fake_handle {
	spawn_v1_resource_type_t type;
	bool live;
} spawn_fake_handle_t;

typedef struct spawn_fake {
	spawn_fake_handle_t handles[32];
	uint64_t next_handle;
	spawn_v1_stage_t fail_stage;
	uint32_t fail_segment;
	uint32_t segment_calls;
	uint32_t child_segments;
	bool child_stack;
	bool child_bootstrap;
	uint8_t bootstrap[64];
	bool bootstrap_finalized;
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
} spawn_fake_t;

static uint64_t fake_handle(spawn_fake_t *fake, spawn_v1_resource_type_t type) {
	uint64_t handle = ++fake->next_handle;
	fake->handles[handle].type = type;
	fake->handles[handle].live = true;
	return handle;
}

static int fake_process_create(void *opaque, uint64_t audit_cookie,
		uint64_t *out) {
	spawn_fake_t *fake = opaque;
	if(audit_cookie != 0x55 || fake->fail_stage == SPAWN_V1_STAGE_PROCESS)
		return -10;
	fake->process_exists = true;
	*out = fake_handle(fake, SPAWN_V1_RESOURCE_PROCESS);
	return 0;
}

static int fake_segment_create(void *opaque, uint64_t process,
		const void *bytes, size_t size, const native_image_v1_segment_t *segment,
		uint64_t *out) {
	spawn_fake_t *fake = opaque;
	uint32_t index = fake->segment_calls++;
	if(!process || !bytes || size == 0 || !segment) return -11;
	if(fake->fail_stage == SPAWN_V1_STAGE_SEGMENT
			&& index == fake->fail_segment) return -12;
	fake->child_segments++;
	*out = fake_handle(fake, SPAWN_V1_RESOURCE_SEGMENT);
	if(fake->fail_unmap_count != 0 && index == fake->fail_segment) {
		fake->segment_unmap_pending = true;
		return -24;
	}
	return 0;
}

static int fake_stack_create(void *opaque, uint64_t process, uint64_t address,
		uint64_t size, uint64_t *out) {
	spawn_fake_t *fake = opaque;
	if(!process || !address || !size || fake->fail_stage == SPAWN_V1_STAGE_STACK)
		return -13;
	fake->child_stack = true;
	*out = fake_handle(fake, SPAWN_V1_RESOURCE_STACK);
	return 0;
}

static int fake_bootstrap_create(void *opaque, uint64_t process,
		uint64_t address, const void *bytes, size_t size, uint64_t *out) {
	spawn_fake_t *fake = opaque;
	if(!process || !address || !bytes || !size
			|| fake->fail_stage == SPAWN_V1_STAGE_BOOTSTRAP) return -14;
	fake->child_bootstrap = true;
	memcpy(fake->bootstrap, bytes, size);
	*out = fake_handle(fake, SPAWN_V1_RESOURCE_BOOTSTRAP);
	return 0;
}

static int fake_bootstrap_patch(void *opaque, uint64_t local_handle,
		size_t offset, uint64_t value) {
	spawn_fake_t *fake = opaque;
	if(!local_handle || fake->process_active || offset > sizeof(fake->bootstrap)
			|| sizeof(fake->bootstrap) - offset < sizeof(value)) return -29;
	memcpy(fake->bootstrap + offset, &value, sizeof(value));
	return 0;
}

static int fake_bootstrap_finalize(void *opaque, uint64_t process,
		uint64_t local_handle, uint64_t address, size_t size) {
	spawn_fake_t *fake = opaque;
	if(!process || !local_handle || !address || !size || fake->process_active)
		return -30;
	fake->bootstrap_finalized = true;
	return 0;
}

static int fake_thread_create(void *opaque, uint64_t process, uint64_t entry,
		uint64_t stack_pointer, uint64_t stack_address, uint64_t stack_size,
		uint64_t bootstrap_address, size_t bootstrap_size, uint64_t fs_base,
		uint64_t *out) {
	spawn_fake_t *fake = opaque;
	(void)fs_base;
	if(!process || !entry || !stack_pointer || !stack_address || !stack_size
			|| !bootstrap_address || !bootstrap_size
			|| fake->fail_stage == SPAWN_V1_STAGE_THREAD) return -15;
	fake->child_thread = true;
	*out = fake_handle(fake, SPAWN_V1_RESOURCE_THREAD);
	return 0;
}

static int fake_cap_install_prepare(void *opaque, uint64_t process,
		uint64_t thread, const spawn_v1_cap_install_t *install,
		uint64_t *out_branch, uint64_t *out) {
	spawn_fake_t *fake = opaque;
	if(!process || !thread || !install || !out_branch || !out
			|| fake->process_active)
		return -21;
	uint64_t expected_source = install->source == SPAWN_V1_CAP_SOURCE_PROCESS_SELF
		? process : install->source == SPAWN_V1_CAP_SOURCE_THREAD_SELF
		? thread : install->source_handle;
	if(expected_source == 0 || install->operation != SPAWN_V1_CAP_DERIVE
			|| !(install->capability_flags & CAP_ENTRY_REVOCABLE)) return -22;
	fake->branch_prepares++;
	fake->target_capability_live = true;
	*out_branch = fake_handle(fake, SPAWN_V1_RESOURCE_CAP_BRANCH);
	fake->child_capabilities++;
	*out = 100 + fake->child_capabilities;
	return 0;
}

static int fake_cap_branch_commit(void *opaque, uint64_t branch) {
	spawn_fake_t *fake = opaque;
	if(branch >= TEST_ARRAY_SIZE(fake->handles)
			|| fake->handles[branch].type != SPAWN_V1_RESOURCE_CAP_BRANCH
			|| !fake->handles[branch].live) return -25;
	fake->handles[branch].live = false;
	fake->branch_commits++;
	return 0;
}

static int fake_cap_branch_rollback(void *opaque, uint64_t branch,
		bool *revoke_complete) {
	spawn_fake_t *fake = opaque;
	if(branch >= TEST_ARRAY_SIZE(fake->handles)
			|| fake->handles[branch].type != SPAWN_V1_RESOURCE_CAP_BRANCH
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
	if(!process || !out_identity || fake->process_active) return -23;
	fake->process_identity = 0x12340000 + process;
	fake->inspected_before_start = true;
	*out_identity = fake->process_identity;
	return 0;
}

static int fake_thread_start(void *opaque, uint64_t thread) {
	spawn_fake_t *fake = opaque;
	if(!thread || fake->fail_stage == SPAWN_V1_STAGE_START) return -16;
	fake->process_active = true;
	fake->child_ran = true;
	return 0;
}

static int fake_process_terminate(void *opaque, uint64_t process) {
	spawn_fake_t *fake = opaque;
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
	fake->wait_calls++;
	if(!process || !fake->process_terminated) return -18;
	fake->process_waited = true;
	fake->process_exists = false;
	return 0;
}

static int fake_local_close(void *opaque, spawn_v1_resource_type_t type,
		uint64_t handle) {
	spawn_fake_t *fake = opaque;
	if(handle >= TEST_ARRAY_SIZE(fake->handles) || !fake->handles[handle].live
			|| fake->handles[handle].type != type) return -19;
	if(type == SPAWN_V1_RESOURCE_SEGMENT && fake->segment_unmap_pending) {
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

static const spawn_v1_ops_t fake_ops = {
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

static spawn_v1_request_t fake_request(native_image_v1_t *image,
		uint8_t image_bytes[32], uint8_t bootstrap[64]) {
	*image = (native_image_v1_t) {
		.entry_point = 0x100010,
		.segment_count = 2,
		.segments = {
			{ .virtual_address = 0x100000, .memory_size = 0x1000,
				.data_offset = 0, .data_size = 16,
				.protection = NATIVE_IMAGE_V1_PROT_RX },
			{ .virtual_address = 0x200000, .memory_size = 0x1000,
				.data_offset = 16, .data_size = 16,
				.protection = NATIVE_IMAGE_V1_PROT_RW },
		},
	};
	memset(image_bytes, 0x5a, 32);
	memset(bootstrap, 0xa5, 64);
	return (spawn_v1_request_t) {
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

static const spawn_v1_ledger_entry_t *branch_ledger_entry(
		const spawn_v1_transaction_t *transaction) {
	for(uint32_t i = 0; i < transaction->ledger_count; i++)
		if(transaction->ledger[i].type == SPAWN_V1_RESOURCE_CAP_BRANCH)
			return &transaction->ledger[i];
	return NULL;
}

static bool fault_rollback_test(void) {
	const spawn_v1_stage_t stages[] = {
		SPAWN_V1_STAGE_PROCESS, SPAWN_V1_STAGE_SEGMENT,
		SPAWN_V1_STAGE_STACK, SPAWN_V1_STAGE_BOOTSTRAP,
		SPAWN_V1_STAGE_THREAD, SPAWN_V1_STAGE_START,
	};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(stages); i++) {
		native_image_v1_t image;
		uint8_t bytes[32], bootstrap[64];
		spawn_v1_request_t request = fake_request(&image, bytes, bootstrap);
		spawn_fake_t fake = { .fail_stage = stages[i], .fail_segment = 1 };
		spawn_v1_transaction_t transaction;
		spawn_v1_transaction_init(&transaction);
		spawn_v1_result_t result;
		TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
			&fake, &result) == SPAWN_V1_BACKEND_ERROR);
		TEST_CHECK(result.failure_stage == stages[i] && !result.started
			&& !fake.child_ran && no_live_handles(&fake));
		if(stages[i] == SPAWN_V1_STAGE_PROCESS) {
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
	native_image_v1_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_v1_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_fake_t fake = {0};
	spawn_v1_transaction_t transaction;
	spawn_v1_transaction_init(&transaction);
	spawn_v1_result_t result;
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_OK);
	TEST_CHECK(result.started && result.process_handle != 0 && fake.child_ran
		&& fake.process_active && !fake.process_terminated
		&& fake.child_segments == 2 && fake.child_stack
		&& fake.child_bootstrap && fake.child_thread
		&& result.process_identity == fake.process_identity
		&& fake.inspected_before_start);
	for(size_t i = 1; i < TEST_ARRAY_SIZE(fake.handles); i++)
		TEST_CHECK(fake.handles[i].live
			== (fake.handles[i].type == SPAWN_V1_RESOURCE_PROCESS));
	spawn_v1_result_mark_post_start_failure(&result, -30);
	TEST_CHECK(result.post_start_failure
		&& result.failure_stage == SPAWN_V1_STAGE_POST_START
		&& fake.process_active && !fake.process_terminated);
	TEST_CHECK(spawn_v1_result_close_process(&result, &fake_ops, &fake) == 0
		&& result.process_handle == 0 && no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake = (spawn_fake_t) { .fail_close_once = true };
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_POST_START_ERROR);
	TEST_CHECK(result.started && result.post_start_failure && fake.process_active
		&& !fake.process_terminated && result.cleanup_handle_count == 1
		&& result.cleanup_handles[0] != 0);
	TEST_CHECK(spawn_v1_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_V1_OK);
	TEST_CHECK(spawn_v1_result_close_process(&result, &fake_ops, &fake) == 0
		&& no_live_handles(&fake));
	return true;
}

static bool cap_policy_test(void) {
	native_image_v1_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_v1_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_v1_cap_install_t install = {
		.source_handle = 7,
		.rights = CAP_RIGHT_CLOSE,
		.operation = SPAWN_V1_CAP_MOVE,
		.source = SPAWN_V1_CAP_SOURCE_HANDLE,
	};
	request.cap_installs = &install;
	request.cap_install_count = 1;
	spawn_fake_t fake = {0};
	spawn_v1_transaction_t transaction;
	spawn_v1_transaction_init(&transaction);
	spawn_v1_result_t result;
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_MOVE_REJECTED && !fake.process_exists);
	install.operation = SPAWN_V1_CAP_DERIVE;
	install.source = SPAWN_V1_CAP_SOURCE_PROCESS_SELF;
	install.source_handle = 0;
	install.rights = CAP_RIGHT_PROCESS_INSPECT | CAP_RIGHT_CLOSE;
	install.capability_flags = CAP_ENTRY_REVOCABLE;
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_OK && fake.process_exists
		&& fake.child_capabilities == 1 && result.installed_capability_count == 1
		&& result.installed_capabilities[0] == 101
		&& fake.branch_prepares == 1 && fake.branch_commits == 1
		&& fake.branch_rollbacks == 0 && fake.target_capability_live);
	TEST_CHECK(spawn_v1_result_close_process(&result, &fake_ops, &fake) == 0);
	request = fake_request(&image, bytes, bootstrap);
	spawn_v1_cap_install_t installs[2] = {
		{ .rights = CAP_RIGHT_PROCESS_INSPECT,
			.capability_flags = CAP_ENTRY_REVOCABLE,
			.operation = SPAWN_V1_CAP_DERIVE,
			.source = SPAWN_V1_CAP_SOURCE_PROCESS_SELF },
		{ .rights = CAP_RIGHT_THREAD_INSPECT,
			.capability_flags = CAP_ENTRY_REVOCABLE,
			.operation = SPAWN_V1_CAP_DERIVE,
			.source = SPAWN_V1_CAP_SOURCE_THREAD_SELF },
	};
	request.cap_installs = installs;
	request.cap_install_count = TEST_ARRAY_SIZE(installs);
	fake = (spawn_fake_t) {0};
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_OK && fake.child_capabilities == 2
		&& result.installed_capability_count == 2);
	TEST_CHECK(spawn_v1_result_close_process(&result, &fake_ops, &fake) == 0);
	request = fake_request(&image, bytes, bootstrap);
	install = (spawn_v1_cap_install_t) {
		.rights = CAP_RIGHT_PROCESS_INSPECT,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.operation = SPAWN_V1_CAP_DERIVE,
		.source = SPAWN_V1_CAP_SOURCE_PROCESS_SELF,
		.expected_object_type = SPAWN_V1_OBJECT_PROCESS,
	};
	request.cap_installs = &install;
	request.cap_install_count = 1;
	fake = (spawn_fake_t) { .fail_stage = SPAWN_V1_STAGE_START };
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_BACKEND_ERROR
		&& fake.branch_prepares == 1 && fake.branch_rollbacks == 1
		&& fake.branch_revoke_attempts == 1 && fake.branch_close_attempts == 1
		&& fake.branch_commits == 0 && !fake.target_capability_live
		&& no_live_handles(&fake));
	install.expected_object_type = SPAWN_V1_OBJECT_THREAD;
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_INVALID_ARGUMENT);
	install.expected_object_type = SPAWN_V1_OBJECT_PROCESS;
	install.bootstrap_tag = 8;
	fake = (spawn_fake_t) {0};
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_OK
		&& *(uint64_t *)(fake.bootstrap + 8) == 101
		&& fake.bootstrap_finalized);
	TEST_CHECK(spawn_v1_result_close_process(&result, &fake_ops, &fake) == 0);
	install.bootstrap_tag = 60;
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_INVALID_ARGUMENT);
	return true;
}

static bool retryable_rollback_test(void) {
	native_image_v1_t image;
	uint8_t bytes[32], bootstrap[64];
	spawn_v1_request_t request = fake_request(&image, bytes, bootstrap);
	spawn_fake_t fake = {
		.fail_stage = SPAWN_V1_STAGE_START,
		.fail_terminate_once = true,
	};
	spawn_v1_transaction_t transaction;
	spawn_v1_transaction_init(&transaction);
	spawn_v1_result_t result;
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_ROLLBACK_ERROR
		&& result.rollback_error == -27 && fake.wait_calls == 0
		&& fake.handles[transaction.process_handle].live);
	TEST_CHECK(spawn_v1_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_V1_OK && fake.wait_calls == 1 && fake.process_waited
		&& no_live_handles(&fake));

	request = fake_request(&image, bytes, bootstrap);
	fake = (spawn_fake_t) { .fail_unmap_count = 2, .fail_segment = 0 };
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_ROLLBACK_ERROR
		&& fake.segment_unmap_pending && !no_live_handles(&fake));
	TEST_CHECK(spawn_v1_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_V1_ROLLBACK_ERROR && fake.segment_unmap_pending);
	TEST_CHECK(spawn_v1_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_V1_OK && !fake.segment_unmap_pending
		&& no_live_handles(&fake));

	spawn_v1_cap_install_t install = {
		.rights = CAP_RIGHT_PROCESS_INSPECT,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.operation = SPAWN_V1_CAP_DERIVE,
		.source = SPAWN_V1_CAP_SOURCE_PROCESS_SELF,
		.expected_object_type = SPAWN_V1_OBJECT_PROCESS,
	};
	request = fake_request(&image, bytes, bootstrap);
	request.cap_installs = &install;
	request.cap_install_count = 1;
	fake = (spawn_fake_t) {
		.fail_stage = SPAWN_V1_STAGE_START,
		.fail_branch_revoke_once = true,
	};
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_ROLLBACK_ERROR
		&& result.rollback_error == -31 && fake.branch_revoke_attempts == 1
		&& fake.branch_close_attempts == 0 && fake.target_capability_live
		&& !no_live_handles(&fake));
	const spawn_v1_ledger_entry_t *branch_entry = branch_ledger_entry(&transaction);
	TEST_CHECK(branch_entry && branch_entry->occupied
		&& !branch_entry->rollback_revoke_complete);
	TEST_CHECK(spawn_v1_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_V1_OK && fake.branch_revoke_attempts == 2
		&& fake.branch_close_attempts == 1 && fake.branch_rollbacks == 1
		&& !fake.target_capability_live && no_live_handles(&fake));

	fake = (spawn_fake_t) {
		.fail_stage = SPAWN_V1_STAGE_START,
		.fail_branch_close_once = true,
	};
	spawn_v1_transaction_init(&transaction);
	TEST_CHECK(spawn_v1_transaction_run(&transaction, &request, &fake_ops,
		&fake, &result) == SPAWN_V1_ROLLBACK_ERROR
		&& result.rollback_error == -32 && fake.branch_revoke_attempts == 1
		&& fake.branch_close_attempts == 1 && !fake.target_capability_live
		&& !no_live_handles(&fake));
	branch_entry = branch_ledger_entry(&transaction);
	TEST_CHECK(branch_entry && branch_entry->occupied
		&& branch_entry->rollback_revoke_complete);
	TEST_CHECK(spawn_v1_transaction_cleanup_local(&transaction, &fake_ops, &fake)
		== SPAWN_V1_OK && fake.branch_revoke_attempts == 1
		&& fake.branch_close_attempts == 2 && fake.branch_rollbacks == 1
		&& no_live_handles(&fake));
	return true;
}

bool spawn_v1_test(void) {
	return fault_rollback_test() && success_and_post_start_test()
		&& cap_policy_test() && retryable_rollback_test();
}
