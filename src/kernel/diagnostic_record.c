#include <kernel/diagnostic_record.h>

#include <utils/atomic.h>
#include <utils/memutils.h>

#define DIAGNOSTIC_RECORD_INTEGRITY_OFFSET UINT64_C(1469598103934665603)
#define DIAGNOSTIC_RECORD_INTEGRITY_PRIME UINT64_C(1099511628211)

typedef struct diagnostic_record_slot {
	volatile uint64_t begin_commit;
	volatile uint64_t sequence;
	volatile uint32_t event;
	volatile int32_t status;
	volatile uint32_t flags;
	volatile uint64_t arguments[4];
	volatile uint64_t integrity;
	volatile uint64_t end_commit;
} diagnostic_record_slot_t;

static diagnostic_record_slot_t diagnostic_slots[DIAGNOSTIC_RECORD_CAPACITY]
	__attribute__((aligned(64)));
static volatile uint64_t diagnostic_next_sequence;
static volatile uint64_t diagnostic_dropped_records;

static uint64_t diagnostic_record_integrity_mix(uint64_t value, uint64_t field) {
	return (value ^ field) * DIAGNOSTIC_RECORD_INTEGRITY_PRIME;
}

uint64_t diagnostic_record_integrity(const diagnostic_record_t *record) {
	uint64_t value = DIAGNOSTIC_RECORD_INTEGRITY_OFFSET;
	value = diagnostic_record_integrity_mix(value, record->sequence);
	value = diagnostic_record_integrity_mix(value, record->event);
	value = diagnostic_record_integrity_mix(value,
		(uint64_t)(int64_t)record->status);
	value = diagnostic_record_integrity_mix(value, record->flags);
	for(size_t i = 0; i < 4; ++i)
		value = diagnostic_record_integrity_mix(value, record->arguments[i]);
	return value;
}

static diagnostic_record_slot_t *diagnostic_record_reserve(uint64_t *sequence) {
	uint64_t current = atomic_load(&diagnostic_next_sequence, ATOMIC_RELAXED);
	while(current < DIAGNOSTIC_RECORD_CAPACITY)
		if(atomic_compare_exchange_strong(&diagnostic_next_sequence, &current,
				current + 1, ATOMIC_RELAXED, ATOMIC_RELAXED))
			break;
	if(current >= DIAGNOSTIC_RECORD_CAPACITY) {
		atomic_fetch_add(&diagnostic_dropped_records, 1, ATOMIC_RELAXED);
		return NULL;
	}
	uint64_t value = current + 1;
	diagnostic_record_slot_t *slot =
		&diagnostic_slots[(value - 1) % DIAGNOSTIC_RECORD_CAPACITY];
	atomic_store(&slot->begin_commit, (value << 1) | 1, ATOMIC_RELAXED);
	atomic_store(&slot->end_commit, (value << 1) | 1, ATOMIC_RELAXED);
	*sequence = value;
	return slot;
}

bool diagnostic_record_publish(diagnostic_event_t event, int status,
		uint32_t flags, uint64_t argument0, uint64_t argument1,
		uint64_t argument2, uint64_t argument3) {
	uint64_t sequence;
	diagnostic_record_slot_t *slot = diagnostic_record_reserve(&sequence);
	if(!slot) return false;
	diagnostic_record_t record = {
		.sequence = sequence,
		.event = event,
		.status = status,
		.flags = flags,
		.arguments = {argument0, argument1, argument2, argument3},
	};
	record.integrity = diagnostic_record_integrity(&record);
	atomic_store(&slot->sequence, record.sequence, ATOMIC_RELAXED);
	atomic_store(&slot->event, record.event, ATOMIC_RELAXED);
	atomic_store(&slot->status, record.status, ATOMIC_RELAXED);
	atomic_store(&slot->flags, record.flags, ATOMIC_RELAXED);
	for(size_t i = 0; i < 4; ++i)
		atomic_store(&slot->arguments[i], record.arguments[i], ATOMIC_RELAXED);
	atomic_store(&slot->integrity, record.integrity, ATOMIC_RELAXED);
	uint64_t committed = sequence << 1;
	atomic_store(&slot->end_commit, committed, ATOMIC_RELEASE);
	atomic_store(&slot->begin_commit, committed, ATOMIC_RELEASE);
	return true;
}

diagnostic_record_snapshot_t diagnostic_record_snapshot(
		diagnostic_record_t *records, size_t capacity) {
	diagnostic_record_snapshot_t snapshot = {
		.next_sequence = atomic_load(&diagnostic_next_sequence, ATOMIC_ACQUIRE),
		.dropped_records = atomic_load(&diagnostic_dropped_records,
			ATOMIC_ACQUIRE),
	};
	size_t available = snapshot.next_sequence < DIAGNOSTIC_RECORD_CAPACITY
		? (size_t)snapshot.next_sequence : DIAGNOSTIC_RECORD_CAPACITY;
	size_t inspected = available < capacity ? available : capacity;
	snapshot.truncated = inspected < available;
	if(inspected == 0) return snapshot;
	snapshot.first_sequence = snapshot.next_sequence - inspected + 1;
	for(uint64_t sequence = snapshot.first_sequence;
			sequence <= snapshot.next_sequence; ++sequence) {
		diagnostic_record_slot_t *slot =
			&diagnostic_slots[(sequence - 1) % DIAGNOSTIC_RECORD_CAPACITY];
		uint64_t expected = sequence << 1;
		uint64_t before = atomic_load(&slot->begin_commit, ATOMIC_ACQUIRE);
		if(before != expected) {
			snapshot.missing_records++;
			continue;
		}
		diagnostic_record_t record = {
			.sequence = atomic_load(&slot->sequence, ATOMIC_RELAXED),
			.event = atomic_load(&slot->event, ATOMIC_RELAXED),
			.status = atomic_load(&slot->status, ATOMIC_RELAXED),
			.flags = atomic_load(&slot->flags, ATOMIC_RELAXED),
		};
		for(size_t i = 0; i < 4; ++i)
			record.arguments[i] = atomic_load(&slot->arguments[i],
				ATOMIC_RELAXED);
		record.integrity = atomic_load(&slot->integrity, ATOMIC_RELAXED);
		uint64_t end = atomic_load(&slot->end_commit, ATOMIC_ACQUIRE);
		uint64_t after = atomic_load(&slot->begin_commit, ATOMIC_ACQUIRE);
		if(before != after || end != expected || record.sequence != sequence
				|| record.integrity != diagnostic_record_integrity(&record)) {
			snapshot.missing_records++;
			continue;
		}
		if(records) records[snapshot.copied_records] = record;
		snapshot.copied_records++;
	}
	return snapshot;
}

#ifdef ZERO_HOST_TEST
void diagnostic_record_test_reset(void) {
	memset(diagnostic_slots, 0, sizeof(diagnostic_slots));
	atomic_store(&diagnostic_next_sequence, 0, ATOMIC_RELAXED);
	atomic_store(&diagnostic_dropped_records, 0, ATOMIC_RELAXED);
}

uint64_t diagnostic_record_test_reserve_incomplete(void) {
	uint64_t sequence = 0;
	(void)diagnostic_record_reserve(&sequence);
	return sequence;
}
#endif
