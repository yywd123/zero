/*
 * Independent, reference-counted resource usage accounting.
 *
 * An account owns immutable per-category quotas and may outlive any process
 * that holds a reference to it. Callers must retain a reference while using
 * the account. Charges and debits are atomic per category.
 */
#pragma once

#define RESOURCE_ACCOUNT_MAX_CATEGORIES 10
#define RESOURCE_ACCOUNT_MAX_DEPTH 8

typedef struct resource_account resource_account_t;
typedef void (*resource_account_release_t)(resource_account_t *account);

typedef enum resource_account_transfer_ticket_state {
	RESOURCE_ACCOUNT_TRANSFER_EMPTY,
	RESOURCE_ACCOUNT_TRANSFER_PREPARED,
	RESOURCE_ACCOUNT_TRANSFER_COMMIT_PENDING_FINISH,
	RESOURCE_ACCOUNT_TRANSFER_ABORT_PENDING_FINISH,
} resource_account_transfer_ticket_state_t;

struct resource_account {
	volatile uint32_t references;
	size_t category_count;
	uint8_t depth;
	struct resource_account *parent;
	uint64_t quotas[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	volatile uint64_t usage[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	volatile uint64_t reservations[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	resource_account_release_t release;
};

typedef struct resource_account_transfer_ticket {
	resource_account_t *source;
	resource_account_t *target;
	resource_account_t *source_reserved[RESOURCE_ACCOUNT_MAX_DEPTH];
	resource_account_t *source_exclusive[RESOURCE_ACCOUNT_MAX_DEPTH];
	resource_account_t *target_exclusive[RESOURCE_ACCOUNT_MAX_DEPTH];
	size_t category;
	uint64_t amount;
	uint8_t source_reserved_count;
	uint8_t source_exclusive_count;
	uint8_t target_exclusive_count;
	resource_account_transfer_ticket_state_t state;
} resource_account_transfer_ticket_t;

/* Initializes caller-owned storage with one initial reference. */
int resource_account_init(resource_account_t *account, const uint64_t *quotas,
	size_t category_count, resource_account_release_t release);
int resource_account_init_child(resource_account_t *account,
	resource_account_t *parent, const uint64_t *quotas, size_t category_count,
	resource_account_release_t release);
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

/*
 * Atomically relocates usage between account hierarchies. Shared ancestors
 * are unchanged, so a full common-ancestor quota cannot reject a net-zero
 * transfer. NULL denotes an unaccounted endpoint. Callers keep non-NULL
 * accounts alive for the duration of the call.
 */
int resource_account_transfer(size_t category, uint64_t amount,
	resource_account_t *source, resource_account_t *target);

/*
 * Prepares a fallible transfer and holds non-NULL endpoint references. The
 * complete source path is reserved against concurrent debit. Target-exclusive
 * usage is reserved immediately; shared ancestor usage and source usage remain
 * unchanged. The caller must commit or abort each successful prepare. A ticket
 * must be zero-initialized before its first prepare.
 */
int resource_account_transfer_prepare(
	resource_account_transfer_ticket_t *ticket, size_t category,
	uint64_t amount, resource_account_t *source, resource_account_t *target);
void resource_account_transfer_abort_deferred(
	resource_account_transfer_ticket_t *ticket);
void resource_account_transfer_commit_deferred(
	resource_account_transfer_ticket_t *ticket);
/* Deferred settlement retains endpoint references until exactly one finish. */
void resource_account_transfer_finish(
	resource_account_transfer_ticket_t *ticket);
void resource_account_transfer_abort(
	resource_account_transfer_ticket_t *ticket);
/* Consumes a prepared ticket and cannot fail. */
void resource_account_transfer_commit(
	resource_account_transfer_ticket_t *ticket);

/* Atomically snapshots a category's current usage and immutable quota. */
int resource_account_read(const resource_account_t *account, size_t category,
	uint64_t *usage, uint64_t *quota);
