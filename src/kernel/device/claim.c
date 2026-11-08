#include <kernel/device_claim.h>
#include <kernel/device_claim_profile_backend.h>
#include <kernel/device_claim_authority.h>

#include <kernel/user_copy.h>
#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>
#include <kernel/wait_token_capability.h>
#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

static irq_spinlock_t claim_lock = {0};
static device_claim_transaction_t transaction_pool[DEVICE_CLAIM_MAX_TRANSACTIONS];
static device_claim_proposal_object_t proposal_pool[DEVICE_CLAIM_MAX_TRANSACTIONS];
static device_claim_receipt_object_t receipt_pool[DEVICE_CLAIM_MAX_RECEIPTS];
static volatile uint32_t transaction_used[DEVICE_CLAIM_MAX_TRANSACTIONS];
static volatile uint32_t proposal_used[DEVICE_CLAIM_MAX_TRANSACTIONS];
static volatile uint32_t receipt_used[DEVICE_CLAIM_MAX_RECEIPTS];
static volatile uint64_t next_claim_identity = 1;
static alignas(8) uint8_t profile_scratch_pool[DEVICE_CLAIM_MAX_TRANSACTIONS]
	[DEVICE_CLAIM_PROFILE_MAX_BYTES];
static volatile uint32_t profile_scratch_used[DEVICE_CLAIM_MAX_TRANSACTIONS];
static device_claim_profile_snapshot_t profile_snapshot_pool[
	DEVICE_CLAIM_MAX_TRANSACTIONS];
static device_claim_manifest_plan_t manifest_scratch_pool[
	DEVICE_CLAIM_MAX_TRANSACTIONS];
static volatile uint32_t proposal_scratch_used[DEVICE_CLAIM_MAX_TRANSACTIONS];

typedef struct claim_state_source_waiter {
	list_node_t node;
	device_claim_transaction_t *transaction;
	wait_operation_t *operation;
	wait_operation_participant_t *participant;
	wait_operation_t **object_slot;
	uint64_t observed_sequence;
	volatile uint32_t callback_owned;
	bool attached;
} claim_state_source_waiter_t;

typedef struct claim_state_wait_operation {
	wait_operation_t operation;
	claim_state_source_waiter_t source;
	deadline_node_t deadline;
	capability_dependency_t dependency;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t dependency_participant;
	wait_operation_participant_t token_participant;
	device_claim_transaction_t *transaction;
	kobject_t *waited_object;
	capability_authority_ref_t authority;
	wait_token_object_t *token;
	uint64_t deadline_generation;
	uint64_t observed_sequence;
	bool deadline_charged;
} claim_state_wait_operation_t;

static void claim_state_wake(device_claim_transaction_t *transaction) {
	claim_state_source_waiter_t *waiters[
		DEVICE_CLAIM_MAX_RECEIPTS + DEVICE_CLAIM_MAX_TRANSACTIONS];
	uint32_t count = 0;
	raw_spinlock_acquire(&transaction->state_wait_lock);
	uint64_t sequence = atomic_load(&transaction->state_sequence, ATOMIC_ACQUIRE);
	list_node_t *node = transaction->state_waiters.next;
	while(node != &transaction->state_waiters) {
		if(count == DEVICE_CLAIM_MAX_RECEIPTS + DEVICE_CLAIM_MAX_TRANSACTIONS)
			panic("device claim state wait: waiter bound exceeded");
		claim_state_source_waiter_t *waiter = container_of(node,
			claim_state_source_waiter_t, node);
		node = node->next;
		if(waiter->observed_sequence == sequence) continue;
		list_remove(&waiter->node);
		list_init(&waiter->node);
		if(waiter->object_slot && *waiter->object_slot == waiter->operation)
			*waiter->object_slot = NULL;
		waiter->attached = false;
		waiter->transaction = NULL;
		if(!wait_operation_get(waiter->operation))
			panic("device claim state wait: callback retain failed");
		atomic_store(&waiter->callback_owned, 1, ATOMIC_RELEASE);
		waiters[count++] = waiter;
	}
	raw_spinlock_release(&transaction->state_wait_lock);
	for(uint32_t i = 0; i < count; i++) {
		claim_state_source_waiter_t *waiter = waiters[i];
		wait_operation_t *operation = waiter->operation;
		(void)wait_operation_complete(operation, WAIT_RESULT_CONDITION, 0);
		(void)sched_wait_operation_wake(operation);
		atomic_store(&waiter->callback_owned, 0, ATOMIC_RELEASE);
		(void)wait_operation_participant_settle(waiter->participant);
		wait_operation_put(operation);
	}
}

static irq_flags_t claim_lock_acquire(void) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&claim_lock);
	return 0;
#else
	return irq_spinlock_acquire(&claim_lock);
#endif
}

static void claim_lock_release(irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&claim_lock);
#else
	irq_spinlock_release(&claim_lock, flags);
#endif
}

irq_flags_t device_claim_lock_acquire(void) {
	return claim_lock_acquire();
}

void device_claim_lock_release(irq_flags_t flags) {
	claim_lock_release(flags);
}

static irq_flags_t claim_process_state_lock(process_t *process) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&process->state_lock.raw);
	return 0;
#else
	return ranked_spinlock_acquire(&process->state_lock);
#endif
}

static void claim_process_state_unlock(process_t *process,
		irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&process->state_lock.raw);
#else
	ranked_spinlock_release(&process->state_lock, flags);
#endif
}

static void *pool_take(void *pool, size_t stride, volatile uint32_t *used,
		size_t capacity, uint8_t *out_slot) {
	for(size_t i = 0; i < capacity; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&used[i], &expected, 1,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		void *entry = (uint8_t *)pool + i * stride;
		memset(entry, 0, stride);
		*out_slot = (uint8_t)i;
		return entry;
	}
	return NULL;
}

static void pool_release(volatile uint32_t *used, uint8_t slot,
		size_t capacity) {
	uint32_t expected = 1;
	if(slot >= capacity || !atomic_compare_exchange_strong(&used[slot], &expected,
			0, ATOMIC_RELEASE, ATOMIC_RELAXED))
		panic("device claim: pool release mismatch");
}

static bool identity_equal(const zero_experimental_device_identity_t *a,
		const zero_experimental_device_identity_t *b) {
	return a->low == b->low && a->high == b->high;
}

static int allocate_identity(zero_experimental_device_identity_t *identity) {
	uint64_t value = atomic_fetch_add(&next_claim_identity, 1, ATOMIC_ACQ_REL);
	if(value == 0 || value == UINT64_MAX) return -EOVERFLOW;
	identity->low = value;
	identity->high = value ^ UINT64_C(0xd3c1a17e5eedbabe);
	return 0;
}

static int proposal_stream_validate(const void *records, uint32_t bytes) {
	if(!records || bytes == 0 || bytes > DEVICE_CLAIM_MAX_RECORD_BYTES
			|| (bytes & 7))
		return -EINVAL;
	uint32_t cursor = 0;
	while(cursor < bytes) {
		if(bytes - cursor < sizeof(zero_experimental_device_record_header_t))
			return -EINVAL;
		zero_experimental_device_record_header_t header;
		memcpy(&header, (const uint8_t *)records + cursor, sizeof(header));
		if(header.size < sizeof(header) || header.size > UINT32_MAX - 7)
			return -EINVAL;
		uint32_t span = (header.size + 7U) & ~7U;
		if(span == 0 || span > bytes - cursor) return -EINVAL;
		cursor += span;
	}
	return cursor == bytes ? 0 : -EINVAL;
}

static bool remove_index_locked(device_claim_transaction_t *transaction) {
	if(!transaction->indexed) return false;
	device_discovery_catalog_object_t *catalog = transaction->catalog;
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(catalog->request_transactions[i] == transaction) {
			catalog->request_transactions[i] = NULL;
			catalog->request_identities[i]
				= (zero_experimental_device_identity_t){0};
			catalog->request_visible[i] = false;
			break;
		}
	transaction->indexed = false;
	return true;
}

static void proposal_detached(void *context, int error) {
	(void)error;
	device_claim_transaction_t *transaction = context;
	(void)device_claim_transaction_abort(transaction, ECANCELED, 0);
}

static void claim_reservations_terminal(void *context, int error) {
	device_claim_transaction_t *transaction = context;
	(void)device_claim_transaction_abort(transaction,
		error < 0 ? -error : ECANCELED, 0);
}

typedef struct claim_publication_context {
	device_claim_transaction_t *transaction;
	cap_handle_t proposal_handle;
	cap_handle_t receipt_handle;
} claim_publication_context_t;

static void claim_publication_commit_callback(void *context) {
	claim_publication_context_t *publication = context;
	device_claim_transaction_t *transaction = publication->transaction;
	atomic_store(&transaction->proposal_handle, publication->proposal_handle,
		ATOMIC_RELAXED);
	transaction->initial_receipt_handle = publication->receipt_handle;
	atomic_store(&transaction->state_sequence, 1, ATOMIC_RELAXED);
	atomic_store(&transaction->snapshot_sequence, 0, ATOMIC_RELAXED);
	atomic_store(&transaction->state, DEVICE_CLAIM_PREPARED, ATOMIC_RELEASE);
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(transaction->catalog->request_transactions[i] == transaction) {
			transaction->catalog->request_visible[i] = true;
			break;
		}
}

typedef struct claim_commit_context {
	device_claim_transaction_t *transaction;
	device_claim_authority_t *claim;
	zero_experimental_device_identity_t claim_identity;
	uint64_t committed_timestamp_ns;
	bool revoke_after_publish;
} claim_commit_context_t;

static void claim_snapshot_begin_locked(device_claim_transaction_t *transaction) {
	atomic_fetch_add(&transaction->snapshot_sequence, 1, ATOMIC_RELAXED);
}

static void claim_snapshot_end_locked(device_claim_transaction_t *transaction) {
	atomic_fetch_add(&transaction->snapshot_sequence, 1, ATOMIC_RELEASE);
	transaction->state_notification_pending = true;
}

static void claim_commit_admitted(void *context) {
	claim_commit_context_t *commit = context;
	raw_spinlock_acquire(&commit->transaction->state_wait_lock);
	claim_snapshot_begin_locked(commit->transaction);
	atomic_store(&commit->transaction->proposal_handle, CAP_HANDLE_INVALID,
		ATOMIC_RELAXED);
	commit->transaction->claim_identity = commit->claim_identity;
	atomic_store(&commit->transaction->state, DEVICE_CLAIM_COMMITTING,
		ATOMIC_RELAXED);
	atomic_fetch_add(&commit->transaction->state_sequence, 1, ATOMIC_RELEASE);
	claim_snapshot_end_locked(commit->transaction);
	raw_spinlock_release(&commit->transaction->state_wait_lock);
}

static void claim_commit_published(void *context) {
	claim_commit_context_t *commit = context;
	commit->revoke_after_publish = device_claim_authority_publish(commit->claim,
		commit->committed_timestamp_ns);
}

static int proposal_records_patch(device_claim_transaction_t *transaction,
		const void *records, uint32_t bytes, cap_handle_t receipt_handle) {
	int ret = proposal_stream_validate(records, bytes);
	if(ret != 0) return ret;
	memcpy(transaction->proposal_records, records, bytes);
	transaction->proposal_record_bytes = bytes;
	uint32_t cursor = 0;
	bool summary_seen = false;
	while(cursor < bytes) {
		zero_experimental_device_record_header_t *header
			= (void *)(transaction->proposal_records + cursor);
		uint32_t span = (header->size + 7U) & ~7U;
		if(header->type == ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_SUMMARY) {
			if(summary_seen || header->size
					!= sizeof(zero_experimental_device_proposal_summary_record_t))
				return -EINVAL;
			zero_experimental_device_proposal_summary_record_t *summary
				= (void *)header;
			summary->receipt_handle = receipt_handle;
			summary_seen = true;
		} else if(header->type
				== ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_INSTALL) {
			if(header->size
					!= sizeof(zero_experimental_device_proposal_install_record_t))
				return -EINVAL;
			zero_experimental_device_proposal_install_record_t *install
				= (void *)header;
			bool found = false;
			uint32_t prepared_count = transaction->profile.resource_count + 2U;
			if(prepared_count > CAP_PUBLICATION_MAX_RESERVATIONS) return -EIO;
			for(uint32_t i = 0; i < prepared_count; i++)
				if(transaction->reservations.reservations[i].tag
						== install->install_tag) {
					install->future_handle
						= transaction->reservations.reservations[i].handle;
					found = true;
					break;
				}
			if(!found) return -ENOENT;
		}
		cursor += span;
	}
	return summary_seen ? 0 : -EINVAL;
}

void device_claim_transaction_get(device_claim_transaction_t *transaction) {
	if(transaction) atomic_fetch_add(&transaction->references, 1, ATOMIC_RELAXED);
}

void device_claim_transaction_put(device_claim_transaction_t *transaction) {
	if(!transaction) return;
	if(atomic_sub_fetch(&transaction->references, 1, ATOMIC_ACQ_REL) != 0) return;
	device_discovery_catalog_object_put(transaction->catalog);
	if(transaction->target_process) kobject_put(&transaction->target_process->object);
	pool_release(transaction_used, transaction->pool_slot,
		DEVICE_CLAIM_MAX_TRANSACTIONS);
}

void device_claim_transaction_publish_committed(
		device_claim_transaction_t *transaction, uint64_t timestamp_ns) {
	raw_spinlock_acquire(&transaction->state_wait_lock);
	claim_snapshot_begin_locked(transaction);
	atomic_store(&transaction->committed_timestamp_ns, timestamp_ns,
		ATOMIC_RELAXED);
	atomic_store(&transaction->proposal_handle, CAP_HANDLE_INVALID,
		ATOMIC_RELAXED);
	atomic_store(&transaction->state, DEVICE_CLAIM_COMMITTED, ATOMIC_RELEASE);
	atomic_fetch_add(&transaction->state_sequence, 1, ATOMIC_RELEASE);
	claim_snapshot_end_locked(transaction);
	transaction->target_release_pending = true;
	raw_spinlock_release(&transaction->state_wait_lock);
}

void device_claim_transaction_publish_revoking(
		device_claim_transaction_t *transaction) {
	raw_spinlock_acquire(&transaction->state_wait_lock);
	uint32_t state = atomic_load(&transaction->state, ATOMIC_ACQUIRE);
	if(state == DEVICE_CLAIM_REVOKING
			|| state == DEVICE_CLAIM_TERMINAL_RELEASED
			|| state == DEVICE_CLAIM_TERMINAL_QUARANTINED
			|| state == DEVICE_CLAIM_TERMINAL_REMOVED) {
		raw_spinlock_release(&transaction->state_wait_lock);
		return;
	}
	claim_snapshot_begin_locked(transaction);
	atomic_store(&transaction->state, DEVICE_CLAIM_REVOKING, ATOMIC_RELEASE);
	atomic_fetch_add(&transaction->state_sequence, 1, ATOMIC_RELEASE);
	claim_snapshot_end_locked(transaction);
	raw_spinlock_release(&transaction->state_wait_lock);
}

void device_claim_transaction_publish_terminal(
		device_claim_transaction_t *transaction, device_claim_state_t terminal,
		uint32_t revoke_reason, uint32_t cleanup_errno, uint64_t timestamp_ns) {
	raw_spinlock_acquire(&transaction->state_wait_lock);
	claim_snapshot_begin_locked(transaction);
	atomic_store(&transaction->revoke_reason, revoke_reason, ATOMIC_RELAXED);
	atomic_store(&transaction->cleanup_errno, cleanup_errno, ATOMIC_RELAXED);
	atomic_store(&transaction->terminal_timestamp_ns, timestamp_ns,
		ATOMIC_RELAXED);
	atomic_store(&transaction->state, terminal, ATOMIC_RELEASE);
	atomic_fetch_add(&transaction->state_sequence, 1, ATOMIC_RELEASE);
	claim_snapshot_end_locked(transaction);
	transaction->target_release_pending = true;
	raw_spinlock_release(&transaction->state_wait_lock);
}

void device_claim_transaction_publish_aborted(
		device_claim_transaction_t *transaction, uint32_t error,
		uint64_t timestamp_ns) {
	raw_spinlock_acquire(&transaction->state_wait_lock);
	claim_snapshot_begin_locked(transaction);
	atomic_store(&transaction->proposal_handle, CAP_HANDLE_INVALID,
		ATOMIC_RELAXED);
	atomic_store(&transaction->commit_errno, error, ATOMIC_RELAXED);
	atomic_store(&transaction->terminal_timestamp_ns, timestamp_ns,
		ATOMIC_RELAXED);
	atomic_store(&transaction->state, DEVICE_CLAIM_ABORTED, ATOMIC_RELEASE);
	atomic_fetch_add(&transaction->state_sequence, 1, ATOMIC_RELEASE);
	claim_snapshot_end_locked(transaction);
	transaction->target_release_pending = true;
	raw_spinlock_release(&transaction->state_wait_lock);
}

void device_claim_transaction_flush_state(
		device_claim_transaction_t *transaction) {
	if(!transaction) return;
	process_t *target = NULL;
	bool wake = false;
	raw_spinlock_acquire(&transaction->state_wait_lock);
	wake = transaction->state_notification_pending;
	transaction->state_notification_pending = false;
	if(transaction->target_release_pending) {
		target = transaction->target_process;
		transaction->target_process = NULL;
		transaction->target_release_pending = false;
	}
	raw_spinlock_release(&transaction->state_wait_lock);
	if(wake) claim_state_wake(transaction);
	if(target) kobject_put(&target->object);
}

static void proposal_release(kobject_t *base) {
	device_claim_proposal_object_t *proposal = container_of(base,
		device_claim_proposal_object_t, object);
	capability_dependency_detach(&proposal->close_dependency);
	(void)device_claim_transaction_abort(proposal->transaction, ECANCELED, 0);
	device_claim_transaction_put(proposal->transaction);
	pool_release(proposal_used, proposal->pool_slot,
		DEVICE_CLAIM_MAX_TRANSACTIONS);
}

static void receipt_release(kobject_t *base) {
	device_claim_receipt_object_t *receipt = container_of(base,
		device_claim_receipt_object_t, object);
	device_claim_transaction_put(receipt->transaction);
	pool_release(receipt_used, receipt->pool_slot, DEVICE_CLAIM_MAX_RECEIPTS);
}

int device_claim_transaction_create(device_discovery_catalog_object_t *catalog,
		const device_claim_profile_snapshot_t *profile,
		uint64_t target_process_identity, uint64_t expiry_ns,
		device_claim_transaction_t **out_transaction) {
	if(!catalog || !profile || !out_transaction || target_process_identity == 0
			|| expiry_ns == 0)
		return -EINVAL;
	*out_transaction = NULL;
	if(!kobject_try_get(&catalog->object)) return -EOBJCLOSED;
	uint8_t slot = 0;
	device_claim_transaction_t *transaction = pool_take(transaction_pool,
		sizeof(*transaction), transaction_used, DEVICE_CLAIM_MAX_TRANSACTIONS,
		&slot);
	if(!transaction) {
		kobject_put(&catalog->object);
		return -ENOSPC;
	}
	transaction->pool_slot = slot;
	transaction->references = 1;
	transaction->catalog = catalog;
	transaction->profile = *profile;
	transaction->target_process_identity = target_process_identity;
	transaction->expiry_ns = expiry_ns;
	transaction->state_wait_lock = (raw_spinlock_t){0};
	list_init(&transaction->state_waiters);
	atomic_store(&transaction->state, DEVICE_CLAIM_BUILDING, ATOMIC_RELAXED);
	capability_publication_reservation_set_init(&transaction->reservations);
	capability_publication_reservation_set_set_terminal(&transaction->reservations,
		claim_reservations_terminal, transaction);
	int ret = allocate_identity(&transaction->proposal_identity);
	if(ret == 0) ret = allocate_identity(&transaction->manifest_identity);
	if(ret == 0) ret = allocate_identity(&transaction->reserved_claim_identity);
	if(ret != 0) {
		device_claim_transaction_put(transaction);
		return ret;
	}
	irq_flags_t flags = device_claim_lock_acquire();
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++) {
		if(!catalog->request_transactions[i]) continue;
		if(identity_equal(&catalog->request_identities[i],
				&profile->request_identity)) {
			device_claim_lock_release(flags);
			device_claim_transaction_put(transaction);
			return -EEXIST;
		}
	}
	uint32_t index = DEVICE_CLAIM_MAX_TRANSACTIONS;
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(!catalog->request_transactions[i]) { index = i; break; }
	if(index == DEVICE_CLAIM_MAX_TRANSACTIONS) {
		device_claim_lock_release(flags);
		device_claim_transaction_put(transaction);
		return -ENOSPC;
	}
	catalog->request_identities[index] = profile->request_identity;
	catalog->request_transactions[index] = transaction;
	catalog->request_visible[index] = false;
	transaction->indexed = true;
	device_claim_transaction_get(transaction);
	device_claim_lock_release(flags);
	*out_transaction = transaction;
	return 0;
}

int device_claim_transaction_create_objects(device_claim_transaction_t *transaction,
		device_claim_proposal_object_t **out_proposal,
		device_claim_receipt_object_t **out_receipt) {
	if(!transaction || !out_proposal || !out_receipt) return -EINVAL;
	*out_proposal = NULL;
	*out_receipt = NULL;
	uint8_t proposal_slot = 0;
	device_claim_proposal_object_t *proposal = pool_take(proposal_pool,
		sizeof(*proposal), proposal_used, DEVICE_CLAIM_MAX_TRANSACTIONS,
		&proposal_slot);
	if(!proposal) return -ENOSPC;
	uint8_t receipt_slot = 0;
	device_claim_receipt_object_t *receipt = pool_take(receipt_pool,
		sizeof(*receipt), receipt_used, DEVICE_CLAIM_MAX_RECEIPTS, &receipt_slot);
	if(!receipt) {
		pool_release(proposal_used, proposal_slot, DEVICE_CLAIM_MAX_TRANSACTIONS);
		return -ENOSPC;
	}
	proposal->pool_slot = proposal_slot;
	proposal->transaction = transaction;
	device_claim_transaction_get(transaction);
	capability_dependency_init(&proposal->close_dependency);
	kobject_init(&proposal->object, KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
		proposal_release);
	receipt->pool_slot = receipt_slot;
	receipt->transaction = transaction;
	device_claim_transaction_get(transaction);
	kobject_init(&receipt->object, KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		receipt_release);
	*out_proposal = proposal;
	*out_receipt = receipt;
	return 0;
}

int device_claim_transaction_publish_prepared(
		device_claim_transaction_t *transaction, cap_handle_t proposal_handle,
		cap_handle_t receipt_handle, const void *proposal_records,
		uint32_t proposal_record_bytes) {
	if(!transaction || proposal_handle == CAP_HANDLE_INVALID
			|| receipt_handle == CAP_HANDLE_INVALID || !proposal_records
			|| proposal_record_bytes == 0
			|| proposal_record_bytes > DEVICE_CLAIM_MAX_RECORD_BYTES)
		return -EINVAL;
	int ret = proposal_stream_validate(proposal_records, proposal_record_bytes);
	if(ret != 0) return ret;
	irq_flags_t flags = claim_lock_acquire();
	if(transaction->state != DEVICE_CLAIM_BUILDING) {
		claim_lock_release(flags);
		return -EALREADY;
	}
	memcpy(transaction->proposal_records, proposal_records,
		proposal_record_bytes);
	transaction->proposal_record_bytes = proposal_record_bytes;
	atomic_store(&transaction->proposal_handle, proposal_handle, ATOMIC_RELAXED);
	transaction->initial_receipt_handle = receipt_handle;
	atomic_store(&transaction->state_sequence, 1, ATOMIC_RELAXED);
	atomic_store(&transaction->snapshot_sequence, 0, ATOMIC_RELAXED);
	atomic_store(&transaction->state, DEVICE_CLAIM_PREPARED, ATOMIC_RELEASE);
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(transaction->catalog->request_transactions[i] == transaction) {
			transaction->catalog->request_visible[i] = true;
			break;
		}
	claim_lock_release(flags);
	return 0;
}

int device_claim_capability_publish(capability_table_t *manager_table,
		capability_table_t *owner_table, device_claim_transaction_t *transaction,
		device_claim_proposal_object_t *proposal,
		device_claim_receipt_object_t *receipt, const void *proposal_records,
		uint32_t proposal_record_bytes, cap_handle_t *out_proposal_handle,
		cap_handle_t *out_receipt_handle,
		cap_handle_t out_future_handles[CAP_PUBLICATION_MAX_RESERVATIONS]) {
	if(!manager_table || !owner_table || !transaction || !proposal || !receipt
			|| !proposal_records || !out_proposal_handle || !out_receipt_handle
			|| !out_future_handles)
		return -EINVAL;
	*out_proposal_handle = CAP_HANDLE_INVALID;
	*out_receipt_handle = CAP_HANDLE_INVALID;
	for(uint32_t i = 0; i < CAP_PUBLICATION_MAX_RESERVATIONS; i++)
		out_future_handles[i] = CAP_HANDLE_INVALID;
	capability_publication_transaction_t publication;
	cap_handle_t install_handles[CAP_PUBLICATION_MAX_INSTALLS];
	capability_publication_init(&publication);
	int ret = capability_publication_add_dependent_install(&publication,
		manager_table, &proposal->object,
		ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_MASK, 0,
		&proposal->close_dependency, proposal_detached, transaction);
	if(ret == 0) ret = capability_publication_add_install(&publication,
		manager_table, &receipt->object,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_MASK, 0);
	if(ret == 0) ret = capability_publication_add_future(&publication,
		&transaction->reservations, manager_table,
		transaction->profile.manager_control_install_tag);
	if(ret == 0) ret = capability_publication_add_future(&publication,
		&transaction->reservations, owner_table,
		transaction->profile.target_bundle_install_tag);
	for(uint16_t i = 0; ret == 0 && i < transaction->profile.resource_count; i++)
		ret = capability_publication_add_future(&publication,
			&transaction->reservations, owner_table,
			transaction->profile.resources[i].output_install_tag);
	if(ret == 0) ret = capability_publication_prepare(&publication,
		install_handles, out_future_handles);
	if(ret == 0) ret = proposal_records_patch(transaction, proposal_records,
		proposal_record_bytes, install_handles[1]);
	claim_publication_context_t context = {
		.transaction = transaction,
		.proposal_handle = install_handles[0],
		.receipt_handle = install_handles[1],
	};
	if(ret == 0) {
		irq_flags_t flags = claim_lock_acquire();
		if(transaction->state != DEVICE_CLAIM_BUILDING) ret = -EALREADY;
		else ret = capability_publication_commit(&publication,
			claim_publication_commit_callback, &context);
		claim_lock_release(flags);
	}
	if(ret != 0) {
		capability_publication_abort(&publication, ret < 0 ? ret : -EIO);
		(void)device_claim_transaction_abort(transaction,
			ret < 0 ? -ret : EIO, 0);
		return ret;
	}
	*out_proposal_handle = install_handles[0];
	*out_receipt_handle = install_handles[1];
	return 0;
}

bool device_claim_transaction_abort(device_claim_transaction_t *transaction,
		int error, uint64_t timestamp_ns) {
	if(!transaction || error <= 0) return false;
	irq_flags_t flags = claim_lock_acquire();
	uint32_t state = atomic_load(&transaction->state, ATOMIC_ACQUIRE);
	if(state != DEVICE_CLAIM_BUILDING && state != DEVICE_CLAIM_PREPARED) {
		claim_lock_release(flags);
		return false;
	}
	bool building = state == DEVICE_CLAIM_BUILDING;
	device_claim_transaction_publish_aborted(transaction, (uint32_t)error,
		timestamp_ns);
	bool drop_index = building && remove_index_locked(transaction);
	claim_lock_release(flags);
	device_claim_transaction_flush_state(transaction);
	capability_publication_reservation_set_abort(&transaction->reservations,
		-ECANCELED);
	if(drop_index) device_claim_transaction_put(transaction);
	return true;
}

void device_claim_proposal_object_put(device_claim_proposal_object_t *proposal) {
	if(proposal) kobject_put(&proposal->object);
}

void device_claim_receipt_object_put(device_claim_receipt_object_t *receipt) {
	if(receipt) kobject_put(&receipt->object);
}

int device_claim_proposal_describe(device_claim_proposal_object_t *proposal,
		uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags) {
	if(!proposal || flags != 0 || (cursor & 7)) return -EINVAL;
	device_claim_transaction_t *transaction = proposal->transaction;
	irq_flags_t lock_flags = claim_lock_acquire();
	if(cursor == transaction->proposal_record_bytes) {
		claim_lock_release(lock_flags);
		return 0;
	}
	if(cursor > transaction->proposal_record_bytes) {
		claim_lock_release(lock_flags);
		return -EINVAL;
	}
	uint32_t current = 0;
	while(current < transaction->proposal_record_bytes) {
		zero_experimental_device_record_header_t header;
		memcpy(&header, transaction->proposal_records + current, sizeof(header));
		uint32_t span = (header.size + 7U) & ~7U;
		if(current == cursor) {
			if(capacity == 0) {
				claim_lock_release(lock_flags);
				return (int)span;
			}
			if(!buffer) {
				claim_lock_release(lock_flags);
				return -EFAULT;
			}
			if(capacity < span) {
				claim_lock_release(lock_flags);
				return -EMSGSIZE;
			}
			memcpy(buffer, transaction->proposal_records + current, span);
			claim_lock_release(lock_flags);
			return (int)span;
		}
		current += span;
	}
	claim_lock_release(lock_flags);
	return -EINVAL;
}

int device_claim_receipt_open(device_discovery_catalog_object_t *catalog,
		const zero_experimental_device_identity_t *request_identity,
		device_claim_receipt_object_t **out_receipt) {
	if(!catalog || !request_identity || !out_receipt) return -EINVAL;
	*out_receipt = NULL;
	irq_flags_t flags = claim_lock_acquire();
	device_claim_transaction_t *transaction = NULL;
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(catalog->request_transactions[i]
				&& catalog->request_visible[i]
				&& identity_equal(&catalog->request_identities[i], request_identity)) {
			transaction = catalog->request_transactions[i];
			device_claim_transaction_get(transaction);
			break;
		}
	claim_lock_release(flags);
	if(!transaction) return -ENOENT;
	uint8_t slot = 0;
	device_claim_receipt_object_t *receipt = pool_take(receipt_pool,
		sizeof(*receipt), receipt_used, DEVICE_CLAIM_MAX_RECEIPTS, &slot);
	if(!receipt) {
		device_claim_transaction_put(transaction);
		return -ENOSPC;
	}
	receipt->pool_slot = slot;
	receipt->transaction = transaction;
	kobject_init(&receipt->object, KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		receipt_release);
	*out_receipt = receipt;
	return 0;
}

int device_claim_receipt_read(device_claim_receipt_object_t *receipt,
		zero_experimental_device_receipt_status_record_t *out_status) {
	if(!receipt || !out_status) return -EINVAL;
	device_claim_transaction_t *transaction = receipt->transaction;
	raw_spinlock_acquire(&transaction->state_wait_lock);
	uint32_t state = atomic_load(&transaction->state, ATOMIC_RELAXED);
	*out_status = (zero_experimental_device_receipt_status_record_t) {
		.header = {
			.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_RECEIPT_STATUS,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(*out_status),
		},
		.request_identity = transaction->profile.request_identity,
		.proposal_identity = transaction->proposal_identity,
		.manifest_identity = transaction->manifest_identity,
		.prepared_proposal_handle = atomic_load(&transaction->proposal_handle,
			ATOMIC_RELAXED),
		.state_sequence = atomic_load(&transaction->state_sequence,
			ATOMIC_RELAXED),
		.state = state == DEVICE_CLAIM_PREPARED
			? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_PREPARED
			: state == DEVICE_CLAIM_COMMITTING
				? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTING
				: state == DEVICE_CLAIM_COMMITTED
					? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED
					: state == DEVICE_CLAIM_ABORTED
						? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED
						: state == DEVICE_CLAIM_REVOKING
							? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_REVOKING
							: state == DEVICE_CLAIM_TERMINAL_RELEASED
									? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED
									: state == DEVICE_CLAIM_TERMINAL_QUARANTINED
											? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_QUARANTINED
											: state == DEVICE_CLAIM_TERMINAL_REMOVED
													? ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_REMOVED
													: 0,
		.commit_errno = atomic_load(&transaction->commit_errno, ATOMIC_RELAXED),
		.cleanup_errno = atomic_load(&transaction->cleanup_errno, ATOMIC_RELAXED),
		.revoke_reason = atomic_load(&transaction->revoke_reason, ATOMIC_RELAXED),
		.claim_identity = transaction->claim_identity,
		.committed_timestamp_ns = atomic_load(&transaction->committed_timestamp_ns,
			ATOMIC_RELAXED),
		.terminal_timestamp_ns = atomic_load(&transaction->terminal_timestamp_ns,
			ATOMIC_RELAXED),
	};
	raw_spinlock_release(&transaction->state_wait_lock);
	return out_status->state == 0 ? -EAGAIN : 0;
}

static void claim_state_dependency_wake(void *context, int error) {
	claim_state_wait_operation_t *wait = context;
	if(wait_operation_complete(&wait->operation, WAIT_RESULT_REVOKED, error))
		(void)sched_wait_operation_wake(&wait->operation);
	(void)wait_operation_participant_settle(&wait->dependency_participant);
}

static void claim_state_deadline_expire(void *context, uint64_t generation) {
	claim_state_wait_operation_t *wait = context;
	if(wait->deadline_generation == generation
			&& wait_operation_complete(&wait->operation, WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
}

static claim_state_wait_operation_t *claim_state_wait_from_participant(
		wait_operation_participant_t *participant, size_t offset) {
	return (claim_state_wait_operation_t *)((uintptr_t)participant - offset);
}

static void claim_state_source_detach(
		wait_operation_participant_t *participant) {
	claim_state_wait_operation_t *wait = claim_state_wait_from_participant(
		participant, offsetof(claim_state_wait_operation_t, source_participant));
	claim_state_source_waiter_t *source = &wait->source;
	device_claim_transaction_t *transaction = source->transaction;
	if(transaction) {
		raw_spinlock_acquire(&transaction->state_wait_lock);
		if(source->attached) {
			list_remove(&source->node);
			list_init(&source->node);
			if(source->object_slot && *source->object_slot == &wait->operation)
				*source->object_slot = NULL;
			source->attached = false;
			source->transaction = NULL;
		}
		raw_spinlock_release(&transaction->state_wait_lock);
	}
	if(atomic_load(&source->callback_owned, ATOMIC_ACQUIRE) == 0)
		(void)wait_operation_participant_settle(participant);
}

static void claim_state_deadline_detach(
		wait_operation_participant_t *participant) {
	claim_state_wait_operation_t *wait = claim_state_wait_from_participant(
		participant, offsetof(claim_state_wait_operation_t, deadline_participant));
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void claim_state_dependency_detach(
		wait_operation_participant_t *participant) {
	claim_state_wait_operation_t *wait = claim_state_wait_from_participant(
		participant, offsetof(claim_state_wait_operation_t,
			dependency_participant));
	if(capability_dependency_try_detach(&wait->dependency))
		(void)wait_operation_participant_settle(participant);
}

static void claim_state_token_detach(
		wait_operation_participant_t *participant) {
	claim_state_wait_operation_t *wait = claim_state_wait_from_participant(
		participant, offsetof(claim_state_wait_operation_t, token_participant));
	if(wait_token_unlink_operation(&wait->token->token, &wait->operation))
		(void)wait_operation_participant_settle(participant);
}

static void claim_state_operation_release(wait_operation_t *operation) {
	claim_state_wait_operation_t *wait = container_of(operation,
		claim_state_wait_operation_t, operation);
	if(wait->deadline_charged
			&& resource_account_debit(operation->account, RESOURCE_DEADLINES, 1) != 0)
		panic("device claim state wait: deadline charge mismatch");
	if(wait->token) wait_token_object_put(wait->token);
	capability_authority_ref_release(&wait->authority);
	if(wait->waited_object) kobject_put(wait->waited_object);
	device_claim_transaction_put(wait->transaction);
}

static int claim_state_wait_result(wait_result_t result, int32_t detail) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_CLOSED: return -EOBJCLOSED;
		case WAIT_RESULT_REVOKED: return detail ? detail : -EKEYREVOKED;
		case WAIT_RESULT_CANCELED:
		case WAIT_RESULT_THREAD_DEATH:
		default: return -ECANCELED;
	}
}

static int claim_state_wait_once(process_t *process, cap_handle_t handle,
		const capability_authority_ref_t *authority,
		device_claim_transaction_t *transaction, kobject_t *waited_object,
		uint64_t observed_sequence, uint64_t deadline_ns,
		wait_token_object_t *token, wait_operation_t **object_slot) {
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(process->resource_account,
		sizeof(claim_state_wait_operation_t), claim_state_operation_release, &base);
	if(ret != 0) return ret;
	claim_state_wait_operation_t *wait = container_of(base,
		claim_state_wait_operation_t, operation);
	list_init(&wait->source.node);
	deadline_node_init(&wait->deadline);
	capability_dependency_init(&wait->dependency);
	wait->transaction = transaction;
	device_claim_transaction_get(transaction);
	if(!kobject_try_get(waited_object)) { ret = -EOBJCLOSED; goto fail; }
	wait->waited_object = waited_object;
	if(!kobject_try_get(authority->object)) { ret = -EOBJCLOSED; goto fail; }
	wait->authority = *authority;
	if(token && !kobject_try_get(&token->object)) { ret = -EOBJCLOSED; goto fail; }
	wait->token = token;
	wait->observed_sequence = observed_sequence;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(process->resource_account,
			RESOURCE_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
	}
	ret = sched_wait_operation_install_current(&wait->operation);
	if(ret != 0) goto fail;
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->dependency_participant, claim_state_dependency_detach);
	if(ret != 0) goto abandon;
	ret = capability_dependency_attach(&process->capabilities, handle,
		&wait->authority, claim_state_dependency_wake, wait, &wait->dependency);
	if(ret != 0) {
		(void)wait_operation_participant_settle(&wait->dependency_participant);
		goto abandon;
	}
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->source_participant, claim_state_source_detach);
	if(ret != 0) goto abandon;
	wait->source.operation = &wait->operation;
	wait->source.participant = &wait->source_participant;
	wait->source.object_slot = object_slot;
	wait->source.observed_sequence = observed_sequence;
	raw_spinlock_acquire(&transaction->state_wait_lock);
	if(atomic_load(&transaction->state_sequence, ATOMIC_ACQUIRE)
			!= observed_sequence) ret = 1;
	else if(*object_slot) ret = -ENOSPC;
	else {
		wait->source.transaction = transaction;
		wait->source.attached = true;
		*object_slot = &wait->operation;
		list_append(&transaction->state_waiters, &wait->source.node);
	}
	raw_spinlock_release(&transaction->state_wait_lock);
	if(ret != 0) goto abandon;
	if(deadline_ns != UINT64_MAX) {
		wait->deadline_generation = 1;
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->deadline_participant, claim_state_deadline_detach);
		if(ret != 0) goto abandon;
		ret = deadline_attach(&wait->deadline, deadline_ns,
			wait->deadline_generation, claim_state_deadline_expire, wait);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->deadline_participant);
			goto abandon;
		}
	}
	if(token) {
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->token_participant, claim_state_token_detach);
		if(ret != 0) goto abandon;
		ret = wait_token_link_operation(&token->token, &wait->operation);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->token_participant);
			goto abandon;
		}
	}
	if(sched_wait_operation_block_current(&wait->operation)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(&wait->operation,
		&detail);
	ret = claim_state_wait_result(result, detail);
	sched_wait_operation_frame_complete(&wait->operation);
	return ret;

abandon:
	if(ret == 1)
		(void)wait_operation_complete(&wait->operation,
			WAIT_RESULT_CONDITION, 0);
	(void)sched_wait_operation_abandon(&wait->operation);
fail:
	wait_operation_put(&wait->operation);
	return ret == 1 ? 0 : ret;
}

int64_t device_claim_state_wait_syscall(process_t *process,
		cap_handle_t handle, uint64_t observed_sequence, uint64_t deadline_ns,
		cap_handle_t wait_token, uint64_t flags) {
	if(flags & ~ZERO_EXPERIMENTAL_DEVICE_STATE_WAIT_NONBLOCK) return -EINVAL;
	bool nonblocking = flags & ZERO_EXPERIMENTAL_DEVICE_STATE_WAIT_NONBLOCK;
	if(nonblocking && (deadline_ns != 0 || wait_token != 0)) return -EINVAL;
	kobject_t *base = NULL;
	int ret = capability_lookup_inspect(&process->capabilities, handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_WAIT_STATE, &base);
	device_claim_transaction_t *transaction = NULL;
	wait_operation_t **object_slot = NULL;
	if(ret == 0) transaction = container_of(base,
		device_claim_receipt_object_t, object)->transaction;
	if(ret == 0) object_slot = &container_of(base,
		device_claim_receipt_object_t, object)->state_wait_operation;
	else if(ret == -EINVAL) {
		ret = capability_lookup_inspect(&process->capabilities, handle,
			KOBJECT_TYPE_DEVICE_CLAIM_CONTROL,
			ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_WAIT_STATE, &base);
		if(ret == 0) {
			device_claim_control_object_t *control = container_of(base,
				device_claim_control_object_t, object);
			transaction = control->claim->transaction;
			object_slot = &control->state_wait_operation;
		}
	}
	capability_authority_ref_t authority = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		handle, &authority);
	wait_token_object_t *token = NULL;
	while(ret == 0) {
		if(atomic_load(&transaction->state_sequence, ATOMIC_ACQUIRE)
				!= observed_sequence) break;
		if(nonblocking) { ret = -EAGAIN; break; }
		if(deadline_ns != UINT64_MAX && clocksource_ns() >= deadline_ns) {
			ret = -ETIMEDOUT;
			break;
		}
		if(!token && wait_token != 0) {
			ret = wait_token_capability_bind(process, wait_token, &token);
			if(ret != 0) break;
		}
		ret = claim_state_wait_once(process, handle, &authority, transaction, base,
			observed_sequence, deadline_ns, token, object_slot);
		if(ret != 0) break;
	}
	if(!nonblocking && token) {
		wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
			: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
			: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
				? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
		(void)wait_token_object_finish(token, result);
	}
	if(token) wait_token_object_put(token);
	capability_authority_ref_release(&authority);
	if(base) kobject_put(base);
	return ret;
}

int device_claim_receipt_forget(device_claim_receipt_object_t *receipt) {
	if(!receipt) return -EINVAL;
	device_claim_transaction_t *transaction = receipt->transaction;
	irq_flags_t flags = claim_lock_acquire();
	uint32_t state = atomic_load(&transaction->state, ATOMIC_ACQUIRE);
	if(state != DEVICE_CLAIM_ABORTED
			&& state != DEVICE_CLAIM_TERMINAL_RELEASED
			&& state != DEVICE_CLAIM_TERMINAL_QUARANTINED
			&& state != DEVICE_CLAIM_TERMINAL_REMOVED) {
		claim_lock_release(flags);
		return -EAGAIN;
	}
	if(!transaction->indexed) {
		claim_lock_release(flags);
		return -ENOENT;
	}
	(void)remove_index_locked(transaction);
	claim_lock_release(flags);
	device_claim_transaction_put(transaction);
	return 0;
}

void device_claim_catalog_kill(device_discovery_catalog_object_t *catalog) {
	if(!catalog) return;
	device_claim_authority_catalog_kill(catalog);
	device_claim_transaction_t *transactions[DEVICE_CLAIM_MAX_TRANSACTIONS] = {0};
	irq_flags_t flags = claim_lock_acquire();
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++) {
		transactions[i] = catalog->request_transactions[i];
		if(transactions[i]) transactions[i]->indexed = false;
		catalog->request_transactions[i] = NULL;
		catalog->request_identities[i] = (zero_experimental_device_identity_t){0};
		catalog->request_visible[i] = false;
	}
	claim_lock_release(flags);
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++) {
		if(!transactions[i]) continue;
		(void)device_claim_transaction_abort(transactions[i], ECANCELED, 0);
		device_claim_transaction_put(transactions[i]);
	}
}

int device_claim_capability_propose(process_t *manager,
		cap_handle_t catalog_handle, cap_handle_t view_handle,
		cap_handle_t target_process_handle, const void *profile_records,
		uint32_t profile_bytes, uint64_t expiry_ns,
		cap_handle_t *out_proposal_handle) {
	if(!manager || !profile_records || !out_proposal_handle) return -EINVAL;
	*out_proposal_handle = CAP_HANDLE_INVALID;
	uint8_t scratch_slot = 0;
	device_claim_profile_snapshot_t *profile = pool_take(profile_snapshot_pool,
		sizeof(*profile), proposal_scratch_used, DEVICE_CLAIM_MAX_TRANSACTIONS,
		&scratch_slot);
	if(!profile) return -ENOMEM;
	device_claim_manifest_plan_t *manifest = &manifest_scratch_pool[scratch_slot];
	memset(manifest, 0, sizeof(*manifest));
	int ret = device_claim_profile_parse(profile_records, profile_bytes, profile);
	if(ret != 0) {
		pool_release(proposal_scratch_used, scratch_slot,
			DEVICE_CLAIM_MAX_TRANSACTIONS);
		return ret;
	}
	uint64_t now = 0;
	if(!clocksource_ns_checked(&now)) ret = -EIO;
	if(ret == 0 && (expiry_ns <= now
			|| expiry_ns - now > DEVICE_CLAIM_MAX_PROPOSAL_TTL_NS))
		ret = -ETIMEDOUT;
	kobject_t *catalog_base = NULL;
	if(ret == 0) ret = capability_lookup(&manager->capabilities, catalog_handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_PROPOSE, &catalog_base);
	kobject_t *view_base = NULL;
	if(ret == 0) ret = capability_lookup(&manager->capabilities, view_handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_VIEW,
		ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_PROPOSE, &view_base);
	process_t *target = NULL;
	if(ret == 0) ret = process_capability_lookup(manager, target_process_handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY,
		&target);
	if(ret == 0 && process_state_load(target) != PROCESS_INERT) ret = -ESTALE;
	device_discovery_catalog_object_t *catalog = catalog_base
		? container_of(catalog_base, device_discovery_catalog_object_t, object)
		: NULL;
	device_discovery_view_object_t *view = view_base
		? container_of(view_base, device_discovery_view_object_t, object) : NULL;
	if(ret == 0 && view->catalog != catalog) ret = -EPERM;
	device_claim_transaction_t *transaction = NULL;
	if(ret == 0) ret = device_claim_transaction_create(catalog, profile,
		target->address_space.identity, expiry_ns, &transaction);
	device_claim_proposal_object_t *proposal = NULL;
	device_claim_receipt_object_t *receipt = NULL;
	if(ret == 0) ret = device_claim_transaction_create_objects(transaction,
		&proposal, &receipt);
	if(ret == 0) ret = device_claim_manifest_build(&view->view, profile,
		&transaction->proposal_identity, &transaction->manifest_identity,
		target->address_space.identity, expiry_ns, manifest);
	if(ret == 0) transaction->manifest = *manifest;
	if(ret == 0) {
		if(!kobject_try_get(&target->object)) ret = -EOBJCLOSED;
		else transaction->target_process = target;
	}
	cap_handle_t receipt_handle = CAP_HANDLE_INVALID;
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	if(ret == 0) {
		irq_flags_t state_flags = claim_process_state_lock(target);
		if(process_state_load(target) != PROCESS_INERT) ret = -ESTALE;
		else ret = device_claim_capability_publish(&manager->capabilities,
			&target->capabilities, transaction, proposal, receipt,
			manifest->records, manifest->record_bytes, out_proposal_handle,
			&receipt_handle, futures);
		claim_process_state_unlock(target, state_flags);
	}
	if(ret != 0 && transaction)
		(void)device_claim_transaction_abort(transaction,
			ret < 0 ? -ret : EIO, 0);
	if(proposal) device_claim_proposal_object_put(proposal);
	if(receipt) device_claim_receipt_object_put(receipt);
	if(transaction) device_claim_transaction_put(transaction);
	if(target) kobject_put(&target->object);
	if(view_base) kobject_put(view_base);
	if(catalog_base) kobject_put(catalog_base);
	pool_release(proposal_scratch_used, scratch_slot,
		DEVICE_CLAIM_MAX_TRANSACTIONS);
	return ret;
}

int64_t device_claim_propose_syscall(process_t *manager,
		cap_handle_t catalog_handle, cap_handle_t view_handle,
		cap_handle_t target_process_handle, uintptr_t user_profile,
		uint64_t profile_bytes, uint64_t expiry_ns) {
	if(profile_bytes > DEVICE_CLAIM_PROFILE_MAX_BYTES) return -E2BIG;
	if(profile_bytes == 0 || profile_bytes > UINT32_MAX || (user_profile & 7))
		return -EINVAL;
	uint8_t slot = 0;
	uint8_t *snapshot = pool_take(profile_scratch_pool,
		DEVICE_CLAIM_PROFILE_MAX_BYTES, profile_scratch_used,
		DEVICE_CLAIM_MAX_TRANSACTIONS, &slot);
	if(!snapshot) return -ENOMEM;
	int ret = copy_from_user(snapshot, (const void *)user_profile,
		(uint32_t)profile_bytes);
	cap_handle_t proposal = CAP_HANDLE_INVALID;
	if(ret == 0) ret = device_claim_capability_propose(manager, catalog_handle,
		view_handle, target_process_handle, snapshot, (uint32_t)profile_bytes,
		expiry_ns, &proposal);
	pool_release(profile_scratch_used, slot, DEVICE_CLAIM_MAX_TRANSACTIONS);
	return ret == 0 ? (int64_t)proposal : ret;
}

int64_t device_claim_proposal_describe_syscall(process_t *manager,
		cap_handle_t proposal_handle, uint64_t cursor, uintptr_t user_buffer,
		uint64_t capacity, uint64_t flags) {
	if(cursor > UINT32_MAX || capacity > UINT32_MAX || flags > UINT32_MAX)
		return -ERANGE;
	kobject_t *base = NULL;
	int ret = capability_lookup(&manager->capabilities, proposal_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
		ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_DESCRIBE, &base);
	alignas(8) uint8_t record[128];
	uint32_t kernel_capacity = capacity > sizeof(record)
		? sizeof(record) : (uint32_t)capacity;
	if(ret == 0) ret = device_claim_proposal_describe(container_of(base,
		device_claim_proposal_object_t, object), (uint32_t)cursor,
		capacity == 0 ? NULL : record, kernel_capacity, (uint32_t)flags);
	if(base) kobject_put(base);
	if(ret <= 0 || capacity == 0) return ret;
	if((uint32_t)ret > sizeof(record)) return -EIO;
	int copy_ret = copy_to_user((void *)user_buffer, record, (uint32_t)ret);
	return copy_ret == 0 ? ret : copy_ret;
}

int64_t device_claim_receipt_open_syscall(process_t *manager,
		cap_handle_t catalog_handle, uint64_t request_low, uint64_t request_high) {
	kobject_t *base = NULL;
	int ret = capability_lookup(&manager->capabilities, catalog_handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_RECEIPT_OPEN, &base);
	device_claim_receipt_object_t *receipt = NULL;
	zero_experimental_device_identity_t request = {
		.low = request_low,
		.high = request_high,
	};
	if(ret == 0) ret = device_claim_receipt_open(container_of(base,
		device_discovery_catalog_object_t, object), &request, &receipt);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = capability_install(&manager->capabilities,
		&receipt->object, ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_MASK, 0, &handle);
	if(receipt) device_claim_receipt_object_put(receipt);
	if(base) kobject_put(base);
	return ret == 0 ? (int64_t)handle : ret;
}

int64_t device_claim_receipt_state_read_syscall(process_t *manager,
		cap_handle_t receipt_handle, uintptr_t user_buffer,
		uint64_t capacity, uint64_t flags) {
	if(capacity > UINT32_MAX || flags > UINT32_MAX) return -ERANGE;
	if(flags != 0) return -EINVAL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&manager->capabilities, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base);
	if(ret != 0) return ret;
	if(capacity == 0) {
		kobject_put(base);
		return sizeof(zero_experimental_device_receipt_status_record_t);
	}
	if(capacity < sizeof(zero_experimental_device_receipt_status_record_t)) {
		kobject_put(base);
		return -EMSGSIZE;
	}
	zero_experimental_device_receipt_status_record_t status;
	ret = device_claim_receipt_read(container_of(base,
		device_claim_receipt_object_t, object), &status);
	kobject_put(base);
	if(ret != 0) return ret;
	ret = copy_to_user((void *)user_buffer, &status, sizeof(status));
	return ret == 0 ? (int64_t)sizeof(status) : ret;
}

int64_t device_claim_receipt_forget_syscall(process_t *manager,
		cap_handle_t receipt_handle) {
	kobject_t *base = NULL;
	int ret = capability_lookup(&manager->capabilities, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_FORGET, &base);
	if(ret == 0) ret = device_claim_receipt_forget(container_of(base,
		device_claim_receipt_object_t, object));
	if(base) kobject_put(base);
	return ret;
}

int device_claim_commit_at(process_t *manager, cap_handle_t proposal_handle,
		uint64_t now) {
	if(!manager) return -EINVAL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&manager->capabilities, proposal_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
		ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_COMMIT, &base);
	if(ret != 0) return ret;
	device_claim_proposal_object_t *proposal = container_of(base,
		device_claim_proposal_object_t, object);
	device_claim_transaction_t *transaction = proposal->transaction;
	device_claim_transaction_get(transaction);
	process_t *target = NULL;
	irq_flags_t claim_flags = claim_lock_acquire();
	uint32_t transaction_state = atomic_load(&transaction->state, ATOMIC_ACQUIRE);
	if(transaction_state == DEVICE_CLAIM_PREPARED
			&& transaction->target_process
			&& kobject_try_get(&transaction->target_process->object))
		target = transaction->target_process;
	claim_lock_release(claim_flags);
	if(transaction_state != DEVICE_CLAIM_PREPARED) {
		ret = transaction_state == DEVICE_CLAIM_COMMITTING
			? -EINPROGRESS : -EALREADY;
		goto out;
	}
	if(!target) { ret = -ESTALE; goto out; }
	if(now >= transaction->expiry_ns) ret = -ETIMEDOUT;
	if(ret != 0) goto out;
	const device_claim_profile_backend_t *backend
		= device_claim_profile_backend_get(transaction->manifest.backend_kind);
	if(!backend) { ret = -ENOTSUP; goto out; }
	ret = device_discovery_snapshot_revalidate(&transaction->catalog->domain,
		&transaction->manifest.device_locator,
		transaction->manifest.device_generation,
		transaction->manifest.device_incarnation,
		transaction->manifest.topology_generation,
		&transaction->manifest.private_binding);
	if(ret != 0) goto out;
	device_claim_staged_resources_t staged;
	ret = device_claim_authority_stage(transaction, target, backend,
		&transaction->reserved_claim_identity, &staged);
	if(ret != 0) goto out;
	device_claim_control_object_t *control = staged.control;
	device_claim_bundle_object_t *bundle = staged.bundle;
	capability_authority_ref_t authority = {0};
	ret = capability_authority_ref_acquire(&manager->capabilities,
		proposal_handle, &authority);
	capability_publication_transaction_t publication;
	capability_publication_init(&publication);
	if(ret == 0) ret = capability_publication_add_consume(&publication,
		&manager->capabilities, proposal_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
		ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_COMMIT, &authority);
	if(ret == 0) ret = capability_publication_adopt(&publication,
		&transaction->reservations);
	if(ret == 0) ret = capability_publication_add_adopted_install(&publication,
		transaction->profile.manager_control_install_tag, &control->object,
		ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_READ_STATE
			| ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_REVOKE
			| ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_WAIT_STATE
			| CAP_RIGHT_CLOSE, 0);
	if(ret == 0) ret = capability_publication_add_adopted_install(&publication,
		transaction->profile.target_bundle_install_tag, &bundle->object,
		ZERO_EXPERIMENTAL_DEVICE_BUNDLE_RIGHT_DESCRIBE | CAP_RIGHT_CLOSE, 0);
	for(uint16_t i = 0; ret == 0 && i < transaction->manifest.resource_count; i++) {
		device_claim_manifest_resource_t *resource
			= &transaction->manifest.resources[i];
		kobject_t *object = staged.objects[i];
		if(!object) { ret = -EIO; break; }
		ret = capability_publication_add_adopted_install(&publication,
			resource->output_install_tag, object,
			resource->resource.granted_operation_rights | CAP_RIGHT_CLOSE, 0);
	}
	cap_handle_t installed[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t unused[CAP_PUBLICATION_MAX_RESERVATIONS];
	irq_flags_t state_flags = 0;
	bool state_locked = false;
	if(ret == 0) {
		state_flags = claim_process_state_lock(target);
		state_locked = true;
		if(process_state_load(target) != PROCESS_INERT) ret = -ESTALE;
		else {
			uint32_t current = atomic_load(&transaction->state, ATOMIC_ACQUIRE);
			if(current != DEVICE_CLAIM_PREPARED)
				ret = current == DEVICE_CLAIM_COMMITTING
					? -EINPROGRESS : -EALREADY;
		}
	}
	if(ret == 0) ret = capability_publication_prepare(&publication,
		installed, unused);
	claim_commit_context_t context = {
		.transaction = transaction,
		.claim = control->claim,
		.claim_identity = transaction->reserved_claim_identity,
		.committed_timestamp_ns = now,
	};
	if(ret == 0) ret = capability_publication_admit(&publication,
		claim_commit_admitted, &context);
	if(ret == 0) ret = device_claim_authority_catalog_reserve(control->claim);
	if(ret == 0) ret = backend->prepare(control->claim, &staged);
	bool lease_pinned = ret == 0
		&& device_claim_authority_mmio_leases_pinned(control->claim);
	if(ret == 0) ret = capability_publication_commit(&publication,
		claim_commit_published, &context);
	if(state_locked) {
		claim_process_state_unlock(target, state_flags);
		state_locked = false;
	}
	device_claim_transaction_flush_state(transaction);
	if(ret == 0 && context.revoke_after_publish)
		(void)device_claim_authority_revoke(control->claim, 3);
	if(lease_pinned)
		device_claim_authority_mmio_lease_unpin(control->claim);
	if(lease_pinned && atomic_load(&control->claim->state, ATOMIC_ACQUIRE)
			== DEVICE_CLAIM_AUTHORITY_REVOKING)
		(void)device_claim_authority_revoke(control->claim, 2);
	if(ret != 0 && publication.state == CAP_PUBLICATION_ADMITTED) {
		device_claim_authority_abort(control->claim);
		capability_publication_abort_admitted(&publication, ret);
		device_claim_transaction_publish_aborted(transaction, (uint32_t)-ret, now);
	} else if(ret != 0)
		capability_publication_abort(&publication, ret);
	device_claim_transaction_flush_state(transaction);
	capability_authority_ref_release(&authority);
	for(uint16_t i = 0; i < staged.mmio_count; i++)
		device_claim_mmio_resource_object_put(staged.mmios[i]);
	for(uint16_t i = 0; i < staged.pio_count; i++)
		device_claim_pio_resource_object_put(staged.pios[i]);
	device_claim_irq_resource_object_put(staged.irq);
	device_claim_bundle_object_put(bundle);
	device_claim_control_object_put(control);
out:
	if(target) kobject_put(&target->object);
	device_claim_transaction_put(transaction);
	kobject_put(base);
	return ret;
}

int64_t device_claim_commit_syscall(process_t *manager,
		cap_handle_t proposal_handle) {
	uint64_t now = 0;
	if(!clocksource_ns_checked(&now)) return -EIO;
	return device_claim_commit_at(manager, proposal_handle, now);
}
