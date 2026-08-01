#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <service/experimental/registry_runtime.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/memory_slice.h>

typedef struct fake_syscalls {
	uint64_t numbers[64];
	uint64_t arguments[64][6];
	uint32_t count;
	uint64_t next_handle;
	uint64_t failure_numbers[8];
	int64_t failure_results[8];
	uint32_t failure_count;
	uint32_t failure_index;
	uint64_t slice_parent;
	uint64_t slice_rights;
	uint32_t slice_flags;
} fake_syscalls_t;

static void fail_next(fake_syscalls_t *fake, uint64_t number, int64_t result) {
	uint32_t index = fake->failure_count++;
	if(index >= 8) abort();
	fake->failure_numbers[index] = number;
	fake->failure_results[index] = result;
}

static int64_t fake_syscall(void *opaque, uint64_t number,
		uint64_t argument0, uint64_t argument1, uint64_t argument2,
		uint64_t argument3, uint64_t argument4, uint64_t argument5) {
	fake_syscalls_t *fake = opaque;
	if(fake->count >= 64) return -SYSCALL_ENOSPC;
	uint32_t index = fake->count++;
	fake->numbers[index] = number;
	fake->arguments[index][0] = argument0;
	fake->arguments[index][1] = argument1;
	fake->arguments[index][2] = argument2;
	fake->arguments[index][3] = argument3;
	fake->arguments[index][4] = argument4;
	fake->arguments[index][5] = argument5;
	if(fake->failure_index < fake->failure_count
			&& fake->failure_numbers[fake->failure_index] == number)
		return fake->failure_results[fake->failure_index++];
	switch(number) {
		case SYSCALL_CAP_DUPLICATE:
		case SYSCALL_CAP_DERIVE:
		case SYSCALL_MEMORY_CREATE:
			return (int64_t)++fake->next_handle;
		case ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE: {
			const zero_experimental_memory_slice_create_descriptor_t *descriptor
				= (const void *)(uintptr_t)argument0;
			fake->slice_parent = descriptor->parent_memory;
			fake->slice_rights = descriptor->rights;
			fake->slice_flags = descriptor->capability_flags;
			return (int64_t)++fake->next_handle;
		}
		default:
			return 0;
	}
}

int64_t zero_syscall6(uint64_t number, uint64_t argument0,
		uint64_t argument1, uint64_t argument2, uint64_t argument3,
		uint64_t argument4, uint64_t argument5) {
	(void)number;
	(void)argument0;
	(void)argument1;
	(void)argument2;
	(void)argument3;
	(void)argument4;
	(void)argument5;
	return -SYSCALL_ENOSYS;
}

static int check(bool condition, const char *message) {
	if(condition) return 0;
	fprintf(stderr, "registry backend test: %s\n", message);
	return 1;
}

static int branch_test(void) {
	fake_syscalls_t fake = { .next_handle = 100 };
	zero_experimental_registry_backend_t backend;
	zero_experimental_registry_backend_init(&backend, fake_syscall, &fake, 0, 0);
	uint64_t branch = 0;
	uint64_t target = 0;
	int result = backend.worker.capability_branch_prepare(&backend, 10, 20,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | CAP_RIGHT_CLOSE, 0, &branch,
		&target);
	if(check(result == 0 && branch == 101 && target == 102,
			"branch prepare handles")) return 1;
	if(check(fake.numbers[0] == SYSCALL_CAP_DUPLICATE
			&& fake.arguments[0][1]
				== (ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND
					| ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_RIGHTS)
			&& fake.arguments[0][2] == ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_FLAGS,
			"branch staging attenuation")) return 1;
	if(check(fake.numbers[1] == SYSCALL_CAP_DERIVE
			&& fake.arguments[1][0] == branch
			&& fake.arguments[1][1] == 20,
			"target derives from local staging source")) return 1;
	if(check(backend.worker.capability_branch_rollback(&backend, branch) == 0,
			"rollback succeeds")) return 1;
	if(check(fake.numbers[2] == SYSCALL_CAP_REVOKE
			&& fake.arguments[2][0] == branch,
			"rollback revokes local staging source")) return 1;
	if(check(fake.numbers[3] == SYSCALL_CAP_CLOSE
			&& fake.arguments[3][0] == branch,
			"rollback closes only after revoke")) return 1;
	if(check(backend.worker.capability_close(&backend, 20, target)
			== -SYSCALL_ENOTSUP && fake.count == 4,
			"remote close is unavailable")) return 1;

	fake_syscalls_t duplicate_failure = {0};
	zero_experimental_registry_backend_init(&backend, fake_syscall, &duplicate_failure, 0, 0);
	fail_next(&duplicate_failure, SYSCALL_CAP_DUPLICATE, -SYSCALL_EPERM);
	result = backend.worker.capability_branch_prepare(&backend, 10, 20,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND, 0, &branch, &target);
	if(check(result == -SYSCALL_EPERM && branch == 0 && target == 0
			&& duplicate_failure.count == 1,
			"source authority errno is preserved")) return 1;

	fake_syscalls_t target_failure = { .next_handle = 300 };
	zero_experimental_registry_backend_init(&backend, fake_syscall, &target_failure, 0, 0);
	fail_next(&target_failure, SYSCALL_CAP_DERIVE, -SYSCALL_EDQUOT);
	result = backend.worker.capability_branch_prepare(&backend, 11, 21,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE, CAP_ENTRY_REVOCABLE,
		&branch, &target);
	if(check(result == -SYSCALL_EDQUOT && branch == 0 && target == 0
			&& target_failure.count == 4
			&& target_failure.numbers[2] == SYSCALL_CAP_REVOKE
			&& target_failure.numbers[3] == SYSCALL_CAP_CLOSE
			&& target_failure.arguments[1][0] == 301
			&& target_failure.arguments[1][1] == 21
			&& target_failure.arguments[1][2]
				== ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
			&& target_failure.arguments[1][3] == CAP_ENTRY_REVOCABLE,
			"target authority errno and parameters are preserved")) return 1;

	fake_syscalls_t revoke_failure = { .next_handle = 500 };
	zero_experimental_registry_backend_init(&backend, fake_syscall, &revoke_failure, 0, 0);
	fail_next(&revoke_failure, SYSCALL_CAP_DERIVE, -SYSCALL_EDQUOT);
	fail_next(&revoke_failure, SYSCALL_CAP_REVOKE, -SYSCALL_EBUSY);
	result = backend.worker.capability_branch_prepare(&backend, 12, 22,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND, 0, &branch, &target);
	if(check(result == -SYSCALL_EDQUOT && branch == 501 && target == 0
			&& revoke_failure.count == 3,
			"derive failure returns rollback branch ownership")) return 1;
	if(check(backend.worker.capability_branch_rollback(&backend, branch) == 0
			&& revoke_failure.numbers[3] == SYSCALL_CAP_REVOKE
			&& revoke_failure.numbers[4] == SYSCALL_CAP_CLOSE,
			"rollback debt retries revoke then close")) return 1;

	fake_syscalls_t close_failure = { .next_handle = 600 };
	zero_experimental_registry_backend_init(&backend, fake_syscall, &close_failure, 0, 0);
	result = backend.worker.capability_branch_prepare(&backend, 13, 23,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND, 0, &branch, &target);
	if(check(result == 0 && branch == 601, "close fault branch prepare"))
		return 1;
	fail_next(&close_failure, SYSCALL_CAP_CLOSE, -SYSCALL_EBUSY);
	if(check(backend.worker.capability_branch_rollback(&backend, branch)
			== -SYSCALL_EBUSY, "rollback close failure is reported")) return 1;
	uint32_t retry_index = close_failure.count;
	if(check(backend.worker.capability_branch_rollback(&backend, branch) == 0
			&& close_failure.count == retry_index + 1
			&& close_failure.numbers[retry_index] == SYSCALL_CAP_CLOSE,
			"rollback close retry does not revoke an invalid handle")) return 1;
	return 0;
}

static int plan_test(void) {
	zero_experimental_registry_endpoint_limits_t limits = {
		.queue_depth = 8,
		.maximum_inline_bytes = 128,
		.maximum_queued_inline_bytes = 1024,
	};
	zero_experimental_registry_publication_endpoint_plan_t plan;
	if(check(zero_experimental_registry_publication_endpoint_plan(&limits, &plan)
			== 0, "publication plan")) return 1;
	if(check(plan.listener.limits.queue_depth == 8
			&& plan.listener.limits.maximum_inline_bytes == 128
			&& plan.listener.source_rights
				== ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK,
			"listener request is service-owned")) return 1;
	if(check(plan.lease.limits.queue_depth == 1
			&& plan.lease.limits.maximum_inline_bytes == 0
			&& plan.lease.limits.maximum_attachments == 0,
			"lease is fixed and bounded")) return 1;
	if(check(plan.provider_listener_rights
			== (ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
				| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN
				| CAP_RIGHT_CLOSE)
			&& plan.provider_listener_flags == 0
			&& plan.provider_lease_rights
				== (ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND
					| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN
					| CAP_RIGHT_CLOSE)
			&& plan.provider_lease_flags == 0,
			"provider rights match the frozen protocol")) return 1;
	limits.maximum_queued_inline_bytes = 64;
	if(check(zero_experimental_registry_publication_endpoint_plan(&limits, &plan)
			== -SYSCALL_EINVAL, "invalid listener limits rejected")) return 1;
	return 0;
}

static int result_slice_test(void) {
	void *scratch = aligned_alloc(ZERO_PAGE_SIZE, ZERO_PAGE_SIZE);
	if(!scratch) return 1;
	fake_syscalls_t fake = { .next_handle = 200 };
	zero_experimental_registry_backend_t backend;
	zero_experimental_registry_backend_init(&backend, fake_syscall, &fake,
		(uintptr_t)scratch, ZERO_PAGE_SIZE);
	const uint8_t bytes[] = {1, 2, 3, 4};
	uint64_t source = 0;
	int result = backend.worker.result_slice_create(&backend, bytes,
		sizeof(bytes), &source);
	if(check(result == 0 && source == 202
			&& memcmp(scratch, bytes, sizeof(bytes)) == 0,
			"result slice create")) goto fail;
	if(check(fake.numbers[0] == SYSCALL_MEMORY_CREATE
			&& fake.arguments[0][1]
				== (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
					| CAP_RIGHT_MEMORY_SEAL
					| ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE
					| ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_RIGHTS)
			&& fake.arguments[0][2] == ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_FLAGS,
			"result parent authority")) goto fail;
	if(check(fake.slice_parent == 201
			&& fake.slice_rights == (ZERO_EXPERIMENTAL_REGISTRY_RESULT_TARGET_RIGHTS
				| ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_RIGHTS)
			&& fake.slice_flags == ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_FLAGS,
			"result slice authority")) goto fail;
	fail_next(&fake, SYSCALL_MEMORY_UNMAP, -SYSCALL_EIO);
	if(check(backend.worker.result_slice_seal(&backend, source) == -SYSCALL_EIO
			&& backend.result_source == source && backend.result_memory == 201
			&& backend.result_memory_mapped && backend.result_memory_sealed,
			"seal cleanup failure poisons without clearing state")) goto fail;
	if(check(backend.worker.result_slice_seal(&backend, source) == 0,
			"result slice seal cleanup retry")) goto fail;
	uint64_t branch = 0;
	uint64_t target = 0;
	if(check(backend.worker.result_slice_install_prepare(&backend, source, 30,
			&branch, &target) == 0 && branch != 0 && target != 0,
			"result install branch")) goto fail;
	fail_next(&fake, SYSCALL_CAP_CLOSE, -SYSCALL_EBUSY);
	if(check(backend.worker.capability_close(&backend, 0, source)
			== -SYSCALL_EBUSY && backend.result_source == source,
			"source close failure retains retry state")) goto fail;
	if(check(backend.worker.capability_close(&backend, 0, source) == 0
			&& backend.result_source == 0,
			"local result source close retry")) goto fail;
	if(check(backend.worker.capability_branch_commit(&backend, branch) == 0,
			"result branch commit")) goto fail;
	free(scratch);
	return 0;
fail:
	free(scratch);
	return 1;
}

static int result_create_cleanup_retry_test(void) {
	void *scratch = aligned_alloc(ZERO_PAGE_SIZE, ZERO_PAGE_SIZE);
	if(!scratch) return 1;
	fake_syscalls_t fake = { .next_handle = 400 };
	zero_experimental_registry_backend_t backend;
	zero_experimental_registry_backend_init(&backend, fake_syscall, &fake,
		(uintptr_t)scratch, ZERO_PAGE_SIZE);
	fail_next(&fake, SYSCALL_MEMORY_PROTECT, -SYSCALL_EPERM);
	fail_next(&fake, SYSCALL_MEMORY_UNMAP, -SYSCALL_EIO);
	const uint8_t bytes[] = {5, 6, 7, 8};
	uint64_t source = 0;
	int result = backend.worker.result_slice_create(&backend, bytes,
		sizeof(bytes), &source);
	if(check(result == -SYSCALL_EPERM && source == 0
			&& backend.result_memory == 401 && backend.result_memory_mapped,
			"create preserves original errno and poisoned cleanup state"))
		goto fail;
	result = backend.worker.result_slice_create(&backend, bytes,
		sizeof(bytes), &source);
	if(check(result == 0 && source == 403 && backend.result_memory == 402,
			"create retries poisoned cleanup before allocating")) goto fail;
	if(check(backend.worker.capability_close(&backend, 0, source) == 0,
			"retry test cleanup")) goto fail;
	free(scratch);
	return 0;
fail:
	free(scratch);
	return 1;
}

int main(void) {
	return branch_test() || plan_test() || result_slice_test()
		|| result_create_cleanup_retry_test();
}
