#include <kernel/diagnostic_record.h>

#include <pthread.h>

#include "test.h"

static void *publish_records(void *private) {
	uintptr_t writer = (uintptr_t)private;
	for(size_t i = 0; i < 8; ++i)
		if(!diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_KERNEL_ENTER,
				0, DIAGNOSTIC_RECORD_FLAG_PERCPU_UNAVAILABLE, writer, i, 0, 0))
			return (void *)1;
	return NULL;
}

bool diagnostic_record_test(void) {
	diagnostic_record_t records[DIAGNOSTIC_RECORD_CAPACITY];
	diagnostic_record_test_reset();
	diagnostic_record_snapshot_t snapshot = diagnostic_record_snapshot(records,
		TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.next_sequence == 0 && snapshot.copied_records == 0
		&& snapshot.missing_records == 0 && !snapshot.truncated);

	TEST_CHECK(diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_MEMORY_READY,
		-7, DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE, 1, 2, 3, 4));
	snapshot = diagnostic_record_snapshot(records, TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.first_sequence == 1 && snapshot.next_sequence == 1
		&& snapshot.copied_records == 1 && records[0].sequence == 1
		&& records[0].event == DIAGNOSTIC_EVENT_BOOT_MEMORY_READY
		&& records[0].status == -7 && records[0].arguments[3] == 4
		&& records[0].integrity == diagnostic_record_integrity(&records[0]));

	diagnostic_record_test_reset();
	for(size_t i = 0; i < DIAGNOSTIC_RECORD_CAPACITY; ++i)
		TEST_CHECK(diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_KERNEL_ENTER,
			0, 0, i, 0, 0, 0));
	for(size_t i = 0; i < 8; ++i)
		TEST_CHECK(!diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_KERNEL_ENTER,
			0, 0, i, 0, 0, 0));
	snapshot = diagnostic_record_snapshot(records, TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.first_sequence == 1
		&& snapshot.next_sequence == DIAGNOSTIC_RECORD_CAPACITY
		&& snapshot.copied_records == DIAGNOSTIC_RECORD_CAPACITY
		&& snapshot.dropped_records == 8 && records[0].arguments[0] == 0
		&& records[DIAGNOSTIC_RECORD_CAPACITY - 1].arguments[0]
			== DIAGNOSTIC_RECORD_CAPACITY - 1);
	snapshot = diagnostic_record_snapshot(records, 4);
	TEST_CHECK(snapshot.truncated
		&& snapshot.first_sequence == DIAGNOSTIC_RECORD_CAPACITY - 3
		&& snapshot.copied_records == 4
		&& records[0].arguments[0] == DIAGNOSTIC_RECORD_CAPACITY - 4);

	diagnostic_record_test_reset();
	uint64_t incomplete = diagnostic_record_test_reserve_incomplete();
	TEST_CHECK(incomplete == 1);
	for(size_t i = 0; i < DIAGNOSTIC_RECORD_CAPACITY; ++i)
		diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_GUARDED_STACK,
			0, 0, i, 0, 0, 0);
	snapshot = diagnostic_record_snapshot(records, TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.next_sequence == DIAGNOSTIC_RECORD_CAPACITY
		&& snapshot.missing_records == 1
		&& snapshot.copied_records == DIAGNOSTIC_RECORD_CAPACITY - 1
		&& snapshot.dropped_records == 1);

	diagnostic_record_test_reset();
	pthread_t writers[4];
	for(uintptr_t i = 0; i < TEST_ARRAY_SIZE(writers); ++i)
		TEST_CHECK(pthread_create(&writers[i], NULL, publish_records,
			(void *)i) == 0);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(writers); ++i) {
		void *result;
		TEST_CHECK(pthread_join(writers[i], &result) == 0 && result == NULL);
	}
	snapshot = diagnostic_record_snapshot(records, TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.next_sequence == 32 && snapshot.copied_records == 32
		&& snapshot.missing_records == 0 && snapshot.dropped_records == 0);
	for(size_t i = 0; i < snapshot.copied_records; ++i)
		TEST_CHECK(records[i].sequence == i + 1);
	return true;
}
