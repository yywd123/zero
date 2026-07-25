#include <kernel/resource_account.h>

#include <utils/atomic.h>
#include <utils/debug.h>

int resource_account_init(resource_account_t *account, const uint64_t *quotas,
	size_t category_count, resource_account_release_t release) {
	if(!account || !quotas || !release || category_count == 0
			|| category_count > RESOURCE_ACCOUNT_MAX_CATEGORIES)
		return -EINVAL;

	account->references = 1;
	account->category_count = category_count;
	account->release = release;
	for(size_t category = 0; category < category_count; ++category) {
		account->quotas[category] = quotas[category];
		account->usage[category] = 0;
	}
	return 0;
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
	if(references == 1) account->release(account);
}

int resource_account_charge(resource_account_t *account, size_t category,
	uint64_t amount) {
	if(!account || category >= account->category_count) return -EINVAL;

	uint64_t usage = atomic_load(&account->usage[category], ATOMIC_RELAXED);
	while(1) {
		if(amount > UINT64_MAX - usage) return -EOVERFLOW;
		uint64_t charged = usage + amount;
		if(charged > account->quotas[category]) return -EDQUOT;
		if(atomic_compare_exchange_weak(&account->usage[category], &usage,
				charged, ATOMIC_ACQ_REL, ATOMIC_RELAXED))
			return 0;
	}
}

int resource_account_debit(resource_account_t *account, size_t category,
	uint64_t amount) {
	if(!account || category >= account->category_count) return -EINVAL;

	uint64_t usage = atomic_load(&account->usage[category], ATOMIC_RELAXED);
	while(1) {
		if(amount > usage) return -ERANGE;
		if(atomic_compare_exchange_weak(&account->usage[category], &usage,
				usage - amount, ATOMIC_ACQ_REL, ATOMIC_RELAXED))
			return 0;
	}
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
