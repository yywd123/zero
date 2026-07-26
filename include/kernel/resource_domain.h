#pragma once

#include <kernel/capability.h>
#include <kernel/kobject.h>
#include <kernel/resource_account.h>
#include <utils/lock.h>

#define RESOURCE_DOMAIN_MAX_DEPTH RESOURCE_ACCOUNT_MAX_DEPTH
#define RESOURCE_DOMAIN_IMPLEMENTATION_MAX_QUOTA (1ULL << 52)

struct process;

typedef enum resource_category {
	RESOURCE_CHILD_DOMAINS = 0,
	RESOURCE_PROCESSES = 1,
	RESOURCE_THREADS = 2,
	RESOURCE_CAP_ENTRIES = 3,
	RESOURCE_COMMITTED_PAGES = 4,
	RESOURCE_ENDPOINT_FIXED_BYTES = 5,
	RESOURCE_QUEUED_MESSAGE_BYTES = 6,
	RESOURCE_WAITERS = 7,
	RESOURCE_DEADLINES = 8,
	RESOURCE_FUTEX_REGISTRATIONS = 9,
	RESOURCE_CATEGORY_COUNT = 10,
} resource_category_t;

typedef struct resource_domain {
	kobject_t object;
	resource_account_t account;
	ranked_spinlock_t lock;
	uint64_t identity;
	uint64_t audit_cookie;
	bool child_charge_held;
} resource_domain_t;

int resource_domain_create_root(resource_domain_t **out_domain);
int resource_domain_create_child(resource_domain_t *parent,
	const uint64_t quotas[RESOURCE_CATEGORY_COUNT], uint64_t audit_cookie,
	resource_domain_t **out_domain);
int resource_domain_lookup(struct process *caller, cap_handle_t handle,
	uint64_t rights, resource_domain_t **out_domain);
int64_t resource_domain_capability_create_syscall(struct process *caller,
	uintptr_t user_descriptor);

#ifdef ZERO_HOST_TEST
typedef struct resource_domain_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
} resource_domain_test_backend_t;
void resource_domain_set_test_backend(
	const resource_domain_test_backend_t *backend);
#endif
