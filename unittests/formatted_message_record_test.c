#include <kernel/formatted_message_record.h>

#include <pthread.h>

#include "test.h"

static void *publish_messages(void *private) {
	uintptr_t writer = (uintptr_t)private;
	for(size_t i = 0; i < 8; ++i)
		if(!formatted_message_record_publish(
				FORMATTED_MESSAGE_BOOT_MEMORY_SUMMARY,
				FORMATTED_MESSAGE_SOURCE_BOOT, 0, writer, i, 0, 0))
			return (void *)1;
	return NULL;
}

bool formatted_message_record_test(void) {
	formatted_message_record_t records[FORMATTED_MESSAGE_RECORD_CAPACITY];
	formatted_message_record_test_reset();
	formatted_message_record_snapshot_t snapshot =
		formatted_message_record_snapshot(records, TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.next_sequence == 0 && snapshot.copied_records == 0
		&& snapshot.first_available_sequence == 0
		&& snapshot.overwritten_records == 0 && !snapshot.truncated);

	TEST_CHECK(formatted_message_record_publish(
		FORMATTED_MESSAGE_BOOT_MEMORY_SUMMARY,
		FORMATTED_MESSAGE_SOURCE_BOOT, 3, 1, 2, 3, 4));
	snapshot = formatted_message_record_snapshot(records,
		TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.first_available_sequence == 1
		&& snapshot.first_sequence == 1 && snapshot.next_sequence == 1
		&& snapshot.copied_records == 1 && records[0].sequence == 1
		&& records[0].message == FORMATTED_MESSAGE_BOOT_MEMORY_SUMMARY
		&& records[0].source == FORMATTED_MESSAGE_SOURCE_BOOT
		&& records[0].flags == 3 && records[0].arguments[3] == 4
		&& records[0].integrity
			== formatted_message_record_integrity(&records[0]));

	formatted_message_record_test_reset();
	for(size_t i = 0; i < FORMATTED_MESSAGE_RECORD_CAPACITY + 8; ++i)
		TEST_CHECK(formatted_message_record_publish(
			FORMATTED_MESSAGE_BOOT_MEMORY_SUMMARY,
			FORMATTED_MESSAGE_SOURCE_BOOT, 0, i, 0, 0, 0));
	snapshot = formatted_message_record_snapshot(records,
		TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.first_available_sequence == 9
		&& snapshot.first_sequence == 9
		&& snapshot.next_sequence == FORMATTED_MESSAGE_RECORD_CAPACITY + 8
		&& snapshot.copied_records == FORMATTED_MESSAGE_RECORD_CAPACITY
		&& snapshot.overwritten_records == 8 && snapshot.dropped_records == 0
		&& records[0].arguments[0] == 8
		&& records[FORMATTED_MESSAGE_RECORD_CAPACITY - 1].arguments[0]
			== FORMATTED_MESSAGE_RECORD_CAPACITY + 7);
	snapshot = formatted_message_record_snapshot(records, 64);
	TEST_CHECK(snapshot.truncated
		&& snapshot.first_available_sequence == 9
		&& snapshot.first_sequence == FORMATTED_MESSAGE_RECORD_CAPACITY - 55
		&& snapshot.copied_records == 64
		&& records[0].arguments[0] == FORMATTED_MESSAGE_RECORD_CAPACITY - 56);

	formatted_message_record_test_reset();
	TEST_CHECK(formatted_message_record_test_reserve_incomplete() == 1);
	for(size_t i = 0; i < FORMATTED_MESSAGE_RECORD_CAPACITY; ++i)
		formatted_message_record_publish(FORMATTED_MESSAGE_BOOT_MEMORY_SUMMARY,
			FORMATTED_MESSAGE_SOURCE_BOOT, 0, i, 0, 0, 0);
	snapshot = formatted_message_record_snapshot(records,
		TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.first_available_sequence == 2
		&& snapshot.next_sequence == FORMATTED_MESSAGE_RECORD_CAPACITY + 1
		&& snapshot.copied_records == FORMATTED_MESSAGE_RECORD_CAPACITY - 1
		&& snapshot.missing_records == 1 && snapshot.dropped_records == 1
		&& snapshot.overwritten_records == 1);

	formatted_message_record_test_reset();
	pthread_t writers[4];
	for(uintptr_t i = 0; i < TEST_ARRAY_SIZE(writers); ++i)
		TEST_CHECK(pthread_create(&writers[i], NULL, publish_messages,
			(void *)i) == 0);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(writers); ++i) {
		void *result;
		TEST_CHECK(pthread_join(writers[i], &result) == 0 && result == NULL);
	}
	snapshot = formatted_message_record_snapshot(records,
		TEST_ARRAY_SIZE(records));
	TEST_CHECK(snapshot.next_sequence == 32 && snapshot.copied_records == 32
		&& snapshot.missing_records == 0 && snapshot.dropped_records == 0);
	for(size_t i = 0; i < snapshot.copied_records; ++i)
		TEST_CHECK(records[i].sequence == i + 1);
	return true;
}
