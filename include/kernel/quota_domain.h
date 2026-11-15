#pragma once

#include <kernel/capability.h>
#include <kernel/kobject.h>
#include <kernel/quota_account.h>
#include <utils/lock.h>

#define RESOURCE_DOMAIN_MAX_DEPTH QUOTA_ACCOUNT_MAX_DEPTH
#define RESOURCE_DOMAIN_IMPLEMENTATION_MAX_QUOTA (1ULL << 52)

struct process;

typedef enum quota_category {
	QUOTA_CHILD_DOMAINS = 0,
	QUOTA_PROCESSES = 1,
	QUOTA_THREADS = 2,
	QUOTA_CAP_ENTRIES = 3,
	QUOTA_COMMITTED_PAGES = 4,
	QUOTA_ENDPOINT_FIXED_BYTES = 5,
	QUOTA_QUEUED_MESSAGE_BYTES = 6,
	QUOTA_WAITERS = 7,
	QUOTA_DEADLINES = 8,
	QUOTA_FUTEX_REGISTRATIONS = 9,
	QUOTA_CATEGORY_COUNT = 10,
} quota_category_t;

typedef struct quota_domain {
	kobject_t object;
	quota_account_t account;
	ranked_spinlock_t lock;
	uint64_t identity;
	uint64_t audit_cookie;
	bool child_charge_held;
} quota_domain_t;

int quota_domain_create_root(quota_domain_t **out_domain);
int quota_domain_create_child(quota_domain_t *parent,
	const uint64_t quotas[QUOTA_CATEGORY_COUNT], uint64_t audit_cookie,
	quota_domain_t **out_domain);
int quota_domain_lookup(struct process *caller, cap_handle_t handle,
	uint64_t rights, quota_domain_t **out_domain);
int64_t quota_domain_capability_create_syscall(struct process *caller,
	uintptr_t user_descriptor);

#ifdef ZERO_HOST_TEST
typedef struct quota_domain_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
} quota_domain_test_backend_t;
void quota_domain_set_test_backend(
	const quota_domain_test_backend_t *backend);
#endif
