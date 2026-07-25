/*
 * Independent, reference-counted resource usage accounting.
 *
 * An account owns immutable per-category quotas and may outlive any process
 * that holds a reference to it. Callers must retain a reference while using
 * the account. Charges and debits are atomic per category.
 */
#pragma once

#define RESOURCE_ACCOUNT_MAX_CATEGORIES 8

typedef struct resource_account resource_account_t;
typedef void (*resource_account_release_t)(resource_account_t *account);

struct resource_account {
	volatile uint32_t references;
	size_t category_count;
	uint64_t quotas[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	volatile uint64_t usage[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	resource_account_release_t release;
};

/* Initializes caller-owned storage with one initial reference. */
int resource_account_init(resource_account_t *account, const uint64_t *quotas,
	size_t category_count, resource_account_release_t release);
/*
 * The caller must already hold a reference or external synchronization that
 * keeps the storage alive. This derives a reference; it cannot revive a raw
 * pointer whose last owner may already have released it.
 */
bool resource_account_try_get(resource_account_t *account);
/* Drops one reference; the last release invokes the owner callback. */
void resource_account_release(resource_account_t *account);

/*
 * Returns 0 on success, -EINVAL for an invalid account/category,
 * -EOVERFLOW if usage + amount is not representable, or -EDQUOT if it would
 * exceed the category quota.
 */
int resource_account_charge(resource_account_t *account, size_t category,
	uint64_t amount);
/* Returns -ERANGE rather than wrapping if amount exceeds current usage. */
int resource_account_debit(resource_account_t *account, size_t category,
	uint64_t amount);

/* Atomically snapshots a category's current usage and immutable quota. */
int resource_account_read(const resource_account_t *account, size_t category,
	uint64_t *usage, uint64_t *quota);
