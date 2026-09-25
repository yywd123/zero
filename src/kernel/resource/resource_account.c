#include <kernel/resource_account.h>

#include <utils/atomic.h>
#include <kernel/panic.h>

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
		account->reservations[category] = 0;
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
		uint64_t usage = atomic_load(&current->usage[category], ATOMIC_RELAXED);
		uint64_t reservations = atomic_load(&current->reservations[category],
			ATOMIC_RELAXED);
		if(reservations > usage || amount > usage - reservations) {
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
		uint64_t reservations = atomic_load(&current->reservations[category],
			ATOMIC_RELAXED);
		if(reservations > usage || amount > usage - reservations) {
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

static resource_account_t *resource_account_common_ancestor(
		resource_account_t *source, resource_account_t *target) {
	resource_account_t *source_current = source;
	resource_account_t *target_current = target;
	uint8_t source_depth = source ? source->depth : 0;
	uint8_t target_depth = target ? target->depth : 0;
	while(source_current && target_current && source_depth > target_depth) {
		source_current = source_current->parent;
		source_depth--;
	}
	while(source_current && target_current && target_depth > source_depth) {
		target_current = target_current->parent;
		target_depth--;
	}
	while(source_current && target_current && source_current != target_current) {
		source_current = source_current->parent;
		target_current = target_current->parent;
	}
	return source_current == target_current ? source_current : NULL;
}

static void resource_account_transfer_ticket_release(
		resource_account_transfer_ticket_t *ticket) {
	resource_account_t *source = ticket->source;
	resource_account_t *target = ticket->target;
	*ticket = (resource_account_transfer_ticket_t){0};
	if(target && target != source) resource_account_release(target);
	if(source) resource_account_release(source);
}

int resource_account_transfer_prepare(
		resource_account_transfer_ticket_t *ticket, size_t category,
		uint64_t amount, resource_account_t *source, resource_account_t *target) {
	if(!ticket || ticket->state != RESOURCE_ACCOUNT_TRANSFER_EMPTY
			|| (!source && !target)
			|| (source && category >= source->category_count)
			|| (target && category >= target->category_count))
		return -EINVAL;
	if(source && !resource_account_try_get(source)) return -EPIPE;
	if(target && target != source && !resource_account_try_get(target)) {
		if(source) resource_account_release(source);
		return -EPIPE;
	}

	resource_account_transfer_ticket_t prepared = {
		.source = source,
		.target = target,
		.category = category,
		.amount = amount,
	};
	uint64_t flags = resource_account_lock();
	resource_account_t *common = resource_account_common_ancestor(source, target);
	for(resource_account_t *current = source; current; current = current->parent) {
		if(prepared.source_reserved_count == RESOURCE_ACCOUNT_MAX_DEPTH)
			panic("resource_account: transfer source reservation depth exceeded");
		prepared.source_reserved[prepared.source_reserved_count++] = current;
	}
	for(resource_account_t *current = source; current != common;
			current = current->parent) {
		if(prepared.source_exclusive_count == RESOURCE_ACCOUNT_MAX_DEPTH)
			panic("resource_account: transfer source depth exceeded");
		prepared.source_exclusive[prepared.source_exclusive_count++] = current;
	}
	for(resource_account_t *current = target; current != common;
			current = current->parent) {
		if(prepared.target_exclusive_count == RESOURCE_ACCOUNT_MAX_DEPTH)
			panic("resource_account: transfer target depth exceeded");
		prepared.target_exclusive[prepared.target_exclusive_count++] = current;
	}

	int ret = 0;
	for(uint8_t i = 0; ret == 0 && i < prepared.source_reserved_count; i++) {
		resource_account_t *current = prepared.source_reserved[i];
		uint64_t usage = atomic_load(&current->usage[category], ATOMIC_RELAXED);
		uint64_t reservations = atomic_load(&current->reservations[category],
			ATOMIC_RELAXED);
		if(reservations > usage || amount > usage - reservations) {
			ret = -ERANGE;
			break;
		}
	}
	for(uint8_t i = 0; ret == 0 && i < prepared.target_exclusive_count; i++) {
		resource_account_t *current = prepared.target_exclusive[i];
		uint64_t usage = atomic_load(&current->usage[category], ATOMIC_RELAXED);
		if(amount > UINT64_MAX - usage)
			ret = -EOVERFLOW;
		else if(usage + amount > current->quotas[category])
			ret = -EDQUOT;
	}
	if(ret == 0) {
		for(uint8_t i = 0; i < prepared.source_reserved_count; i++)
			atomic_fetch_add(&prepared.source_reserved[i]->reservations[category],
				amount, ATOMIC_RELAXED);
		for(uint8_t i = 0; i < prepared.target_exclusive_count; i++) {
			resource_account_t *current = prepared.target_exclusive[i];
			atomic_fetch_add(&current->usage[category], amount, ATOMIC_RELAXED);
			atomic_fetch_add(&current->reservations[category], amount,
				ATOMIC_RELAXED);
		}
		prepared.state = RESOURCE_ACCOUNT_TRANSFER_PREPARED;
		*ticket = prepared;
	}
	resource_account_unlock(flags);
	if(ret != 0) {
		if(target && target != source) resource_account_release(target);
		if(source) resource_account_release(source);
	}
	return ret;
}

void resource_account_transfer_abort_deferred(
		resource_account_transfer_ticket_t *ticket) {
	if(!ticket || ticket->state != RESOURCE_ACCOUNT_TRANSFER_PREPARED)
		panic("resource_account: invalid transfer abort");
	uint64_t flags = resource_account_lock();
	for(uint8_t i = 0; i < ticket->source_reserved_count; i++)
		atomic_sub_fetch(&ticket->source_reserved[i]->reservations[ticket->category],
			ticket->amount, ATOMIC_RELAXED);
	for(uint8_t i = 0; i < ticket->target_exclusive_count; i++) {
		resource_account_t *current = ticket->target_exclusive[i];
		atomic_sub_fetch(&current->reservations[ticket->category], ticket->amount,
			ATOMIC_RELAXED);
		atomic_sub_fetch(&current->usage[ticket->category], ticket->amount,
			ATOMIC_RELAXED);
	}
	ticket->state = RESOURCE_ACCOUNT_TRANSFER_ABORT_PENDING_FINISH;
	resource_account_unlock(flags);
}

void resource_account_transfer_commit_deferred(
		resource_account_transfer_ticket_t *ticket) {
	if(!ticket || ticket->state != RESOURCE_ACCOUNT_TRANSFER_PREPARED)
		panic("resource_account: invalid transfer commit");
	uint64_t flags = resource_account_lock();
	for(uint8_t i = 0; i < ticket->source_reserved_count; i++)
		atomic_sub_fetch(&ticket->source_reserved[i]
			->reservations[ticket->category], ticket->amount, ATOMIC_RELAXED);
	for(uint8_t i = 0; i < ticket->source_exclusive_count; i++) {
		resource_account_t *current = ticket->source_exclusive[i];
		atomic_sub_fetch(&current->usage[ticket->category], ticket->amount,
			ATOMIC_RELAXED);
	}
	for(uint8_t i = 0; i < ticket->target_exclusive_count; i++)
		atomic_sub_fetch(&ticket->target_exclusive[i]
			->reservations[ticket->category], ticket->amount, ATOMIC_RELAXED);
	ticket->state = RESOURCE_ACCOUNT_TRANSFER_COMMIT_PENDING_FINISH;
	resource_account_unlock(flags);
}

void resource_account_transfer_finish(
		resource_account_transfer_ticket_t *ticket) {
	if(!ticket || (ticket->state
			!= RESOURCE_ACCOUNT_TRANSFER_COMMIT_PENDING_FINISH
			&& ticket->state
				!= RESOURCE_ACCOUNT_TRANSFER_ABORT_PENDING_FINISH))
		panic("resource_account: invalid transfer finish");
	resource_account_transfer_ticket_release(ticket);
}

void resource_account_transfer_abort(
		resource_account_transfer_ticket_t *ticket) {
	resource_account_transfer_abort_deferred(ticket);
	resource_account_transfer_finish(ticket);
}

void resource_account_transfer_commit(
		resource_account_transfer_ticket_t *ticket) {
	resource_account_transfer_commit_deferred(ticket);
	resource_account_transfer_finish(ticket);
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
