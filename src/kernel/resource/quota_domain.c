#include <kernel/quota_domain.h>

#include <kernel/process.h>
#include <kernel/integration_test.h>
#include <kernel/syscall.h>
#include <kernel/syscall_descriptor.h>
#include <mm/kmalloc.h>
#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

static volatile uint64_t quota_domain_next_identity = 1;
#ifdef ZERO_HOST_TEST
static quota_domain_test_backend_t test_backend;

void quota_domain_set_test_backend(
		const quota_domain_test_backend_t *backend) {
	test_backend = backend ? *backend : (quota_domain_test_backend_t){0};
}
#endif

static void *quota_domain_allocate_storage(size_t size) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(size);
#endif
	return kmalloc(size, 0);
}

static void quota_domain_free_storage(void *allocation) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(allocation);
		return;
	}
#endif
	kfree(allocation);
}

static int quota_domain_allocate_identity(uint64_t *out_identity) {
	uint64_t identity = atomic_load(&quota_domain_next_identity,
		ATOMIC_RELAXED);
	while(identity != UINT64_MAX) {
		if(atomic_compare_exchange_weak(&quota_domain_next_identity, &identity,
				identity + 1, ATOMIC_ACQ_REL, ATOMIC_RELAXED)) {
			*out_identity = identity;
			return 0;
		}
	}
	return -EOVERFLOW;
}

static void quota_domain_account_release(quota_account_t *account) {
	quota_domain_t *domain = container_of(account, quota_domain_t, account);
	if(domain->child_charge_held) {
		if(quota_account_debit(account->parent, QUOTA_CHILD_DOMAINS, 1) != 0)
			panic("quota_domain: child charge underflow");
	}
	quota_domain_free_storage(domain);
}

static void quota_domain_release(kobject_t *object) {
	quota_domain_t *domain = container_of(object, quota_domain_t, object);
	quota_account_release(&domain->account);
}

static int quota_domain_allocate(quota_account_t *parent,
		const uint64_t quotas[QUOTA_CATEGORY_COUNT], uint64_t audit_cookie,
		quota_domain_t **out_domain) {
	*out_domain = NULL;
	quota_domain_t *domain = quota_domain_allocate_storage(sizeof(*domain));
	if(!domain) return -ENOMEM;
	memset(domain, 0, sizeof(*domain));
	int ret = quota_domain_allocate_identity(&domain->identity);
	if(ret != 0) {
		quota_domain_free_storage(domain);
		return ret;
	}
	ret = parent
		? quota_account_init_child(&domain->account, parent, quotas,
			QUOTA_CATEGORY_COUNT, quota_domain_account_release)
		: quota_account_init(&domain->account, quotas,
			QUOTA_CATEGORY_COUNT, quota_domain_account_release);
	if(ret != 0) {
		quota_domain_free_storage(domain);
		return ret;
	}
	kobject_init(&domain->object, KOBJECT_TYPE_RESOURCE_DOMAIN,
		quota_domain_release);
	ranked_spinlock_init(&domain->lock, LOCK_RANK_RESOURCE_DOMAIN,
		"quota_domain");
	domain->audit_cookie = audit_cookie;
	*out_domain = domain;
	return 0;
}

int quota_domain_create_root(quota_domain_t **out_domain) {
	if(!out_domain) return -EINVAL;
	uint64_t quotas[QUOTA_CATEGORY_COUNT];
	for(size_t category = 0; category < QUOTA_CATEGORY_COUNT; category++)
		quotas[category] = RESOURCE_DOMAIN_IMPLEMENTATION_MAX_QUOTA;
	INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_QUOTAS, quotas);
	return quota_domain_allocate(NULL, quotas, 0, out_domain);
}

int quota_domain_create_child(quota_domain_t *parent,
		const uint64_t quotas[QUOTA_CATEGORY_COUNT], uint64_t audit_cookie,
		quota_domain_t **out_domain) {
	if(!parent || !quotas || !out_domain) return -EINVAL;
	*out_domain = NULL;
	for(size_t category = 0; category < QUOTA_CATEGORY_COUNT; category++) {
		uint64_t parent_quota;
		if(quotas[category] == 0 || quotas[category] == UINT64_MAX)
			return -EINVAL;
		if(quotas[category] > RESOURCE_DOMAIN_IMPLEMENTATION_MAX_QUOTA)
			return -ERANGE;
		if(quota_account_read(&parent->account, category, NULL,
				&parent_quota) != 0 || quotas[category] > parent_quota)
			return -EPERM;
	}
	int ret = quota_account_charge(&parent->account,
		QUOTA_CHILD_DOMAINS, 1);
	if(ret != 0) return ret;
	quota_domain_t *child = NULL;
	ret = quota_domain_allocate(&parent->account, quotas, audit_cookie,
		&child);
	if(ret != 0) {
		if(quota_account_debit(&parent->account,
				QUOTA_CHILD_DOMAINS, 1) != 0)
			panic("quota_domain: failed create rollback");
		return ret;
	}
	child->child_charge_held = true;
	*out_domain = child;
	return 0;
}

int quota_domain_lookup(process_t *caller, cap_handle_t handle,
		uint64_t rights, quota_domain_t **out_domain) {
	if(!caller || !out_domain) return -EINVAL;
	*out_domain = NULL;
	kobject_t *object = NULL;
	int ret = capability_lookup(&caller->capabilities, handle,
		KOBJECT_TYPE_RESOURCE_DOMAIN, rights, &object);
	if(ret == 0)
		*out_domain = container_of(object, quota_domain_t, object);
	return ret;
}

int64_t quota_domain_capability_create_syscall(process_t *caller,
		uintptr_t user_descriptor) {
	zero_experimental_construction_quota_domain_create_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_CREATE_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0
			|| descriptor.reserved2 != 0 || descriptor.rights == 0
			|| (descriptor.rights
				& ~ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_MASK)
			|| (descriptor.capability_flags & ~CAP_ENTRY_FLAGS_MASK))
		return -EINVAL;
	quota_domain_t *parent = NULL;
	ret = quota_domain_lookup(caller, descriptor.parent_domain,
		ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_CHILD,
		&parent);
	if(ret != 0) return ret;
	const uint64_t quotas[QUOTA_CATEGORY_COUNT] = {
		descriptor.child_domain_quota, descriptor.process_quota,
		descriptor.thread_quota, descriptor.cap_entry_quota,
		descriptor.committed_page_quota,
		descriptor.endpoint_fixed_byte_quota,
		descriptor.queued_message_byte_quota, descriptor.waiter_quota,
		descriptor.deadline_quota, descriptor.futex_registration_quota,
	};
	quota_domain_t *child = NULL;
	ret = quota_domain_create_child(parent, quotas, descriptor.audit_cookie,
		&child);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = capability_install(&caller->capabilities, &child->object,
		descriptor.rights, descriptor.capability_flags,
		&handle);
	if(child) kobject_put(&child->object);
	kobject_put(&parent->object);
	return ret == 0 ? (int64_t)handle : ret;
}
