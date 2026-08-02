#pragma once

#include <kernel/resource_account.h>
#include <kernel/wait_operation.h>
#include <utils/lock.h>

typedef struct waitset_core waitset_core_t;
typedef struct waitset_core_registration waitset_core_registration_t;
typedef struct waitset_core_source_wait waitset_core_source_wait_t;
typedef struct waitset_core_wait waitset_core_wait_t;
typedef void (*waitset_core_owner_release_t)(void *owner);
typedef void (*waitset_core_context_release_t)(void *context);

typedef struct waitset_core_source_ops {
	/* Under the source lock, attach the participant, check readiness, and arm.
	 * Returns 0 when armed, 1 when already ready, or a negative errno. */
	int (*attach_and_arm)(void *source, wait_operation_t *operation,
		waitset_core_source_wait_t *source_wait);
	/* Returns true when no callback can still use source_wait. */
	bool (*try_detach)(void *source, waitset_core_source_wait_t *source_wait);
	bool (*is_ready)(void *source);
} waitset_core_source_ops_t;

struct waitset_core_registration {
	uint64_t id;
	const waitset_core_source_ops_t *ops;
	void *source;
};

struct waitset_core_source_wait {
	wait_operation_participant_t participant;
	waitset_core_registration_t *registration;
};

struct waitset_core {
	ranked_spinlock_t lock;
	volatile uint32_t active;
	waitset_core_wait_t *active_wait;
	waitset_core_registration_t **slots;
	uint32_t capacity;
	uint32_t count;
	uint32_t cursor;
};

typedef struct waitset_core_record {
	uint64_t registration_id;
} waitset_core_record_t;

typedef struct waitset_core_scan {
	waitset_core_wait_t *wait;
	uint32_t record_count;
	bool more;
	bool valid;
	uint64_t generation;
} waitset_core_scan_t;

/* Core, registrations, ops, and sources are caller-owned and immutable while
 * a wait is active. Logical end may precede source callback quiescence; the
 * active wait and participant references retain all source metadata until the
 * final callback settles and wait_release clears the active slot. */

int waitset_core_init(waitset_core_t *core,
	waitset_core_registration_t **slots, uint32_t capacity);
int waitset_core_add(waitset_core_t *core,
	waitset_core_registration_t *registration);
int waitset_core_remove(waitset_core_t *core, uint64_t registration_id,
	waitset_core_registration_t **out_registration);

int waitset_core_wait_begin(waitset_core_t *core, resource_account_t *account,
	waitset_core_wait_t **out_wait);
int waitset_core_wait_begin_owned(waitset_core_t *core,
	resource_account_t *account, void *owner,
	waitset_core_owner_release_t owner_release,
	waitset_core_wait_t **out_wait);
int waitset_core_wait_prepare_owned(waitset_core_t *core,
	resource_account_t *account, void *owner,
	waitset_core_owner_release_t owner_release,
	waitset_core_wait_t **out_wait);
int waitset_core_wait_arm(waitset_core_wait_t *wait);
bool waitset_core_wait_drain_sources(waitset_core_wait_t *wait);
int waitset_core_source_attach(wait_operation_t *operation,
	waitset_core_source_wait_t *source_wait);
wait_operation_t *waitset_core_wait_operation(waitset_core_wait_t *wait);
int waitset_core_wait_set_context(waitset_core_wait_t *wait, void *context,
	waitset_core_context_release_t release);
/* Returns one retained operation reference, or NULL when no wait is active. */
wait_operation_t *waitset_core_active_operation_get(waitset_core_t *core);
int waitset_core_wait_scan(waitset_core_wait_t *wait,
	waitset_core_record_t *records, uint32_t capacity,
	waitset_core_scan_t *out_scan);
int waitset_core_wait_end(waitset_core_wait_t *wait,
	const waitset_core_scan_t *committed_scan);
/* Scheduler-owned syscall frames clear their association before releasing the
 * creator reference. */
int waitset_core_wait_end_retained(waitset_core_wait_t *wait,
	const waitset_core_scan_t *committed_scan);
