#include <kernel/resource_account.h>

#include <utils/atomic.h>
#include <utils/debug.h>

static volatile uint32_t resource_account_transaction_lock;

/*
 * All hierarchy mutations linearize here. This raw IRQ-safe lock may be taken
 * while capability derivation/table locks are held; resource accounting never
 * acquires a capability lock, so the order is capability -> account.
 */
static uint64_t resource_account_lock(void) {
#ifndef ZERO_HOST_TEST
	uint64_t flags;
	asm volatile("pushfq; cli; popq %0" : "=r"(flags) : : "memory");
#else
	uint64_t flags = 0;
#endif
	while(__atomic_exchange_n(&resource_account_transaction_lock, 1,
			__ATOMIC_ACQUIRE))
		asm volatile("pause");
	return flags;
}

static void resource_account_unlock(uint64_t flags) {
	__atomic_store_n(&resource_account_transaction_lock, 0, __ATOMIC_RELEASE);
#ifndef ZERO_HOST_TEST
	asm volatile("pushq %0; popfq" : : "r"(flags) : "memory");
#else
	(void)flags;
#endif
}

static int resource_account_init_common(resource_account_t *account,
		resource_account_t *parent, const uint64_t *quotas,
		size_t category_count, resource_account_release_t release) {
	if(!account || !quotas || !release || category_count == 0
			|| category_count > RESOURCE_ACCOUNT_MAX_CATEGORIES)
		return -EINVAL;
	if(parent && (parent->category_count != category_count
			|| parent->depth >= RESOURCE_ACCOUNT_MAX_DEPTH - 1))
		return parent->depth >= RESOURCE_ACCOUNT_MAX_DEPTH - 1 ? -ELOOP : -EINVAL;
	if(parent && !resource_account_try_get(parent)) return -EPIPE;

	account->references = 1;
	account->category_count = category_count;
	account->depth = parent ? parent->depth + 1 : 0;
	account->parent = parent;
	account->release = release;
	for(size_t category = 0; category < category_count; ++category) {
		account->quotas[category] = quotas[category];
		account->usage[category] = 0;
	}
	return 0;
}

int resource_account_init(resource_account_t *account, const uint64_t *quotas,
		size_t category_count, resource_account_release_t release) {
	return resource_account_init_common(account, NULL, quotas, category_count,
		release);
}

int resource_account_init_child(resource_account_t *account,
		resource_account_t *parent, const uint64_t *quotas,
		size_t category_count, resource_account_release_t release) {
	if(!parent) return -EINVAL;
	return resource_account_init_common(account, parent, quotas, category_count,
		release);
}

bool resource_account_try_get(resource_account_t *account) {
	if(!account) return false;

	uint32_t references = atomic_load(&account->references, ATOMIC_RELAXED);
	while(references != 0 && references != UINT32_MAX) {
		if(atomic_compare_exchange_weak(&account->references, &references,
				references + 1, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			return true;
	}
	return false;
}

void resource_account_release(resource_account_t *account) {
	if(!account) return;

	uint32_t references = atomic_load(&account->references, ATOMIC_RELAXED);
	while(1) {
		if(references == 0)
			panic("resource_account: reference underflow");
		if(atomic_compare_exchange_weak(&account->references, &references,
				references - 1, ATOMIC_ACQ_REL, ATOMIC_RELAXED))
			break;
	}
	if(references == 1) {
		resource_account_t *parent = account->parent;
		account->release(account);
		if(parent) resource_account_release(parent);
	}
}

static int resource_account_charge_one(resource_account_t *account,
		size_t category, uint64_t amount) {
	uint64_t usage = atomic_load(&account->usage[category], ATOMIC_RELAXED);
	while(1) {
		if(amount > UINT64_MAX - usage) return -EOVERFLOW;
		uint64_t next = usage + amount;
		if(next > account->quotas[category]) return -EDQUOT;
		if(atomic_compare_exchange_weak(&account->usage[category], &usage,
				next, ATOMIC_ACQ_REL, ATOMIC_RELAXED))
			return 0;
	}
}

static int resource_account_debit_one(resource_account_t *account,
		size_t category, uint64_t amount) {
	uint64_t usage = atomic_load(&account->usage[category], ATOMIC_RELAXED);
	while(1) {
		if(amount > usage) return -ERANGE;
		if(atomic_compare_exchange_weak(&account->usage[category], &usage,
				usage - amount, ATOMIC_ACQ_REL, ATOMIC_RELAXED))
			return 0;
	}
}

int resource_account_charge(resource_account_t *account, size_t category,
		uint64_t amount) {
	if(!account || category >= account->category_count) return -EINVAL;
	uint64_t flags = resource_account_lock();

	resource_account_t *charged[RESOURCE_ACCOUNT_MAX_DEPTH];
	size_t charged_count = 0;
	for(resource_account_t *current = account; current;
			current = current->parent) {
		int ret = resource_account_charge_one(current, category, amount);
		if(ret != 0) {
			while(charged_count != 0) {
				if(resource_account_debit_one(charged[--charged_count], category,
						amount) != 0)
					panic("resource_account: hierarchical rollback failed");
			}
			resource_account_unlock(flags);
			return ret;
		}
		charged[charged_count++] = current;
	}
	resource_account_unlock(flags);
	return 0;
}

int resource_account_debit(resource_account_t *account, size_t category,
		uint64_t amount) {
	if(!account || category >= account->category_count) return -EINVAL;
	uint64_t flags = resource_account_lock();

	for(resource_account_t *current = account; current;
			current = current->parent) {
		if(amount > atomic_load(&current->usage[category], ATOMIC_RELAXED)) {
			resource_account_unlock(flags);
			return -ERANGE;
		}
	}
	for(resource_account_t *current = account; current;
			current = current->parent)
		atomic_sub_fetch(&current->usage[category], amount, ATOMIC_RELAXED);
	resource_account_unlock(flags);
	return 0;
}

int resource_account_transfer(size_t category, uint64_t amount,
		resource_account_t *source, resource_account_t *target) {
	if((source && category >= source->category_count)
			|| (target && category >= target->category_count)
			|| (!source && !target))
		return -EINVAL;
	if(amount == 0 || source == target) return 0;

	uint64_t flags = resource_account_lock();
	resource_account_t *source_unique = source;
	resource_account_t *target_unique = target;
	uint8_t source_depth = source ? source->depth : 0;
	uint8_t target_depth = target ? target->depth : 0;
	while(source_unique && target_unique && source_depth > target_depth) {
		source_unique = source_unique->parent;
		source_depth--;
	}
	while(source_unique && target_unique && target_depth > source_depth) {
		target_unique = target_unique->parent;
		target_depth--;
	}
	while(source_unique && target_unique && source_unique != target_unique) {
		source_unique = source_unique->parent;
		target_unique = target_unique->parent;
	}
	resource_account_t *common = source_unique == target_unique
		? source_unique : NULL;

	for(resource_account_t *current = source; current != common;
			current = current->parent) {
		uint64_t usage = atomic_load(&current->usage[category], ATOMIC_RELAXED);
		if(amount > usage) {
			resource_account_unlock(flags);
			return -ERANGE;
		}
	}
	for(resource_account_t *current = target; current != common;
			current = current->parent) {
		uint64_t usage = atomic_load(&current->usage[category], ATOMIC_RELAXED);
		if(amount > UINT64_MAX - usage) {
			resource_account_unlock(flags);
			return -EOVERFLOW;
		}
		if(usage + amount > current->quotas[category]) {
			resource_account_unlock(flags);
			return -EDQUOT;
		}
	}

	for(resource_account_t *current = source; current != common;
			current = current->parent)
		atomic_sub_fetch(&current->usage[category], amount, ATOMIC_RELAXED);
	for(resource_account_t *current = target; current != common;
			current = current->parent)
		atomic_fetch_add(&current->usage[category], amount, ATOMIC_RELAXED);
	resource_account_unlock(flags);
	return 0;
}

int resource_account_read(const resource_account_t *account, size_t category,
	uint64_t *usage, uint64_t *quota) {
	if(!account || category >= account->category_count || (!usage && !quota))
		return -EINVAL;
	if(usage)
		*usage = atomic_load(&account->usage[category], ATOMIC_ACQUIRE);
	if(quota) *quota = account->quotas[category];
	return 0;
}
