#include <kernel/formatted_message_record.h>

#include <utils/atomic.h>
#include <utils/memutils.h>

#define FORMATTED_MESSAGE_INTEGRITY_OFFSET UINT64_C(1469598103934665603)
#define FORMATTED_MESSAGE_INTEGRITY_PRIME UINT64_C(1099511628211)

typedef struct formatted_message_record_slot {
	volatile uint64_t begin_commit;
	volatile uint64_t sequence;
	volatile uint32_t message;
	volatile uint32_t source;
	volatile uint32_t flags;
	volatile uint64_t arguments[4];
	volatile uint64_t integrity;
	volatile uint64_t end_commit;
} formatted_message_record_slot_t;

static formatted_message_record_slot_t
	formatted_message_slots[FORMATTED_MESSAGE_RECORD_CAPACITY]
	__attribute__((aligned(64)));
static volatile uint64_t formatted_message_next_sequence;
static volatile uint64_t formatted_message_dropped_records;

static uint64_t formatted_message_integrity_mix(uint64_t value, uint64_t field) {
	return (value ^ field) * FORMATTED_MESSAGE_INTEGRITY_PRIME;
}

uint64_t formatted_message_record_integrity(
		const formatted_message_record_t *record) {
	uint64_t value = FORMATTED_MESSAGE_INTEGRITY_OFFSET;
	value = formatted_message_integrity_mix(value, record->sequence);
	value = formatted_message_integrity_mix(value, record->message);
	value = formatted_message_integrity_mix(value, record->source);
	value = formatted_message_integrity_mix(value, record->flags);
	for(size_t i = 0; i < 4; ++i)
		value = formatted_message_integrity_mix(value, record->arguments[i]);
	return value;
}

static formatted_message_record_slot_t *formatted_message_record_reserve(
		uint64_t *sequence) {
	uint64_t value = atomic_fetch_add(&formatted_message_next_sequence, 1,
		ATOMIC_RELAXED) + 1;
	formatted_message_record_slot_t *slot =
		&formatted_message_slots[(value - 1) % FORMATTED_MESSAGE_RECORD_CAPACITY];
	uint64_t current = atomic_load(&slot->begin_commit, ATOMIC_ACQUIRE);
	uint64_t preparing = (value << 1) | 1;
	if((current & 1) != 0 || !atomic_compare_exchange_strong(
			&slot->begin_commit, &current, preparing, ATOMIC_ACQ_REL,
			ATOMIC_RELAXED)) {
		atomic_fetch_add(&formatted_message_dropped_records, 1,
			ATOMIC_RELAXED);
		return NULL;
	}
	atomic_store(&slot->end_commit, preparing, ATOMIC_RELAXED);
	*sequence = value;
	return slot;
}

bool formatted_message_record_publish(formatted_message_id_t message,
		formatted_message_source_t source, uint32_t flags, uint64_t argument0,
		uint64_t argument1, uint64_t argument2, uint64_t argument3) {
	uint64_t sequence;
	formatted_message_record_slot_t *slot =
		formatted_message_record_reserve(&sequence);
	if(!slot) return false;
	formatted_message_record_t record = {
		.sequence = sequence,
		.message = message,
		.source = source,
		.flags = flags,
		.arguments = {argument0, argument1, argument2, argument3},
	};
	record.integrity = formatted_message_record_integrity(&record);
	atomic_store(&slot->sequence, record.sequence, ATOMIC_RELAXED);
	atomic_store(&slot->message, record.message, ATOMIC_RELAXED);
	atomic_store(&slot->source, record.source, ATOMIC_RELAXED);
	atomic_store(&slot->flags, record.flags, ATOMIC_RELAXED);
	for(size_t i = 0; i < 4; ++i)
		atomic_store(&slot->arguments[i], record.arguments[i], ATOMIC_RELAXED);
	atomic_store(&slot->integrity, record.integrity, ATOMIC_RELAXED);
	uint64_t committed = sequence << 1;
	atomic_store(&slot->end_commit, committed, ATOMIC_RELEASE);
	atomic_store(&slot->begin_commit, committed, ATOMIC_RELEASE);
	return true;
}

formatted_message_record_snapshot_t formatted_message_record_snapshot(
		formatted_message_record_t *records, size_t capacity) {
	formatted_message_record_snapshot_t snapshot = {
		.next_sequence = atomic_load(&formatted_message_next_sequence,
			ATOMIC_ACQUIRE),
		.dropped_records = atomic_load(&formatted_message_dropped_records,
			ATOMIC_ACQUIRE),
	};
	size_t available = snapshot.next_sequence < FORMATTED_MESSAGE_RECORD_CAPACITY
		? (size_t)snapshot.next_sequence : FORMATTED_MESSAGE_RECORD_CAPACITY;
	if(snapshot.next_sequence != 0)
		snapshot.first_available_sequence = snapshot.next_sequence - available + 1;
	snapshot.overwritten_records = snapshot.first_available_sequence > 1
		? snapshot.first_available_sequence - 1 : 0;
	size_t inspected = available < capacity ? available : capacity;
	snapshot.truncated = inspected < available;
	if(inspected == 0) return snapshot;
	snapshot.first_sequence = snapshot.next_sequence - inspected + 1;
	for(uint64_t sequence = snapshot.first_sequence;
			sequence <= snapshot.next_sequence; ++sequence) {
		formatted_message_record_slot_t *slot =
			&formatted_message_slots[(sequence - 1)
				% FORMATTED_MESSAGE_RECORD_CAPACITY];
		uint64_t expected = sequence << 1;
		uint64_t before = atomic_load(&slot->begin_commit, ATOMIC_ACQUIRE);
		if(before != expected) {
			snapshot.missing_records++;
			continue;
		}
		formatted_message_record_t record = {
			.sequence = atomic_load(&slot->sequence, ATOMIC_RELAXED),
			.message = atomic_load(&slot->message, ATOMIC_RELAXED),
			.source = atomic_load(&slot->source, ATOMIC_RELAXED),
			.flags = atomic_load(&slot->flags, ATOMIC_RELAXED),
		};
		for(size_t i = 0; i < 4; ++i)
			record.arguments[i] = atomic_load(&slot->arguments[i],
				ATOMIC_RELAXED);
		record.integrity = atomic_load(&slot->integrity, ATOMIC_RELAXED);
		uint64_t end = atomic_load(&slot->end_commit, ATOMIC_ACQUIRE);
		uint64_t after = atomic_load(&slot->begin_commit, ATOMIC_ACQUIRE);
		if(before != after || end != expected || record.sequence != sequence
				|| record.integrity
					!= formatted_message_record_integrity(&record)) {
			snapshot.missing_records++;
			continue;
		}
		if(records) records[snapshot.copied_records] = record;
		snapshot.copied_records++;
	}
	return snapshot;
}

#ifdef ZERO_HOST_TEST
void formatted_message_record_test_reset(void) {
	memset(formatted_message_slots, 0, sizeof(formatted_message_slots));
	atomic_store(&formatted_message_next_sequence, 0, ATOMIC_RELAXED);
	atomic_store(&formatted_message_dropped_records, 0, ATOMIC_RELAXED);
}

uint64_t formatted_message_record_test_reserve_incomplete(void) {
	uint64_t sequence = 0;
	(void)formatted_message_record_reserve(&sequence);
	return sequence;
}
#endif
