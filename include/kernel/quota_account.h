/*
 * Independent, reference-counted resource usage accounting.
 *
 * An account owns immutable per-category quotas and may outlive any process
 * that holds a reference to it. Callers must retain a reference while using
 * the account. Charges and debits are atomic per category.
 */
#pragma once

#define QUOTA_ACCOUNT_MAX_CATEGORIES 10
#define QUOTA_ACCOUNT_MAX_DEPTH 8

typedef struct quota_account quota_account_t;
typedef void (*quota_account_release_t)(quota_account_t *account);

typedef enum quota_account_transfer_ticket_state {
	RESOURCE_ACCOUNT_TRANSFER_EMPTY,
	RESOURCE_ACCOUNT_TRANSFER_PREPARED,
	RESOURCE_ACCOUNT_TRANSFER_COMMIT_PENDING_FINISH,
	RESOURCE_ACCOUNT_TRANSFER_ABORT_PENDING_FINISH,
} quota_account_transfer_ticket_state_t;

struct quota_account {
	volatile uint32_t references;
	size_t category_count;
	uint8_t depth;
	struct quota_account *parent;
	uint64_t quotas[QUOTA_ACCOUNT_MAX_CATEGORIES];
	volatile uint64_t usage[QUOTA_ACCOUNT_MAX_CATEGORIES];
	volatile uint64_t reservations[QUOTA_ACCOUNT_MAX_CATEGORIES];
	quota_account_release_t release;
};

typedef struct quota_account_transfer_ticket {
	quota_account_t *source;
	quota_account_t *target;
	quota_account_t *source_reserved[QUOTA_ACCOUNT_MAX_DEPTH];
	quota_account_t *source_exclusive[QUOTA_ACCOUNT_MAX_DEPTH];
	quota_account_t *target_exclusive[QUOTA_ACCOUNT_MAX_DEPTH];
	size_t category;
	uint64_t amount;
	uint8_t source_reserved_count;
	uint8_t source_exclusive_count;
	uint8_t target_exclusive_count;
	quota_account_transfer_ticket_state_t state;
} quota_account_transfer_ticket_t;

/* Initializes caller-owned storage with one initial reference. */
int quota_account_init(quota_account_t *account, const uint64_t *quotas,
	size_t category_count, quota_account_release_t release);
int quota_account_init_child(quota_account_t *account,
	quota_account_t *parent, const uint64_t *quotas, size_t category_count,
	quota_account_release_t release);
/*
 * The caller must already hold a reference or external synchronization that
 * keeps the storage alive. This derives a reference; it cannot revive a raw
 * pointer whose last owner may already have released it.
 */
bool quota_account_try_get(quota_account_t *account);
/* Drops one reference; the last release invokes the owner callback. */
void quota_account_release(quota_account_t *account);

/*
 * Returns 0 on success, -EINVAL for an invalid account/category,
 * -EOVERFLOW if usage + amount is not representable, or -EDQUOT if it would
 * exceed the category quota.
 */
int quota_account_charge(quota_account_t *account, size_t category,
	uint64_t amount);
/* Returns -ERANGE rather than wrapping if amount exceeds current usage. */
int quota_account_debit(quota_account_t *account, size_t category,
	uint64_t amount);

/*
 * Atomically relocates usage between account hierarchies. Shared ancestors
 * are unchanged, so a full common-ancestor quota cannot reject a net-zero
 * transfer. NULL denotes an unaccounted endpoint. Callers keep non-NULL
 * accounts alive for the duration of the call.
 */
int quota_account_transfer(size_t category, uint64_t amount,
	quota_account_t *source, quota_account_t *target);

/*
 * Prepares a fallible transfer and holds non-NULL endpoint references. The
 * complete source path is reserved against concurrent debit. Target-exclusive
 * usage is reserved immediately; shared ancestor usage and source usage remain
 * unchanged. The caller must commit or abort each successful prepare. A ticket
 * must be zero-initialized before its first prepare.
 */
int quota_account_transfer_prepare(
	quota_account_transfer_ticket_t *ticket, size_t category,
	uint64_t amount, quota_account_t *source, quota_account_t *target);
void quota_account_transfer_abort_deferred(
	quota_account_transfer_ticket_t *ticket);
void quota_account_transfer_commit_deferred(
	quota_account_transfer_ticket_t *ticket);
/* Deferred settlement retains endpoint references until exactly one finish. */
void quota_account_transfer_finish(
	quota_account_transfer_ticket_t *ticket);
void quota_account_transfer_abort(
	quota_account_transfer_ticket_t *ticket);
/* Consumes a prepared ticket and cannot fail. */
void quota_account_transfer_commit(
	quota_account_transfer_ticket_t *ticket);

/* Atomically snapshots a category's current usage and immutable quota. */
int quota_account_read(const quota_account_t *account, size_t category,
	uint64_t *usage, uint64_t *quota);
