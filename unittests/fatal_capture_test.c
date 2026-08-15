#include <kernel/fatal_capture.h>

#include <pthread.h>
#include <string.h>

#include "test.h"

typedef struct publish_context {
	x86_crash_slot_t *slot;
	x86_crash_record_t record;
	bool published;
} publish_context_t;

static void *publish_crash(void *private) {
	publish_context_t *context = private;
	context->published = x86_crash_slot_publish(context->slot,
		&context->record);
	return NULL;
}

bool fatal_capture_test(void) {
	x86_crash_slot_t slot = {0};
	x86_crash_record_t record;
	TEST_CHECK(!x86_crash_slot_snapshot(&slot, &record));
	TEST_CHECK(x86_crash_slot_snapshot_state(&slot, &record)
		== X86_CRASH_SLOT_MISSING);

	x86_crash_record_t first = {
		.source = X86_CRASH_SOURCE_IST,
		.flags = X86_CRASH_VALID_GPRS | X86_CRASH_VALID_RSP
			| X86_CRASH_VALID_SS | X86_CRASH_FROM_IST,
		.apic_id = 7,
		.vector = INTERRUPT_VECTOR_NMI,
		.regs.rax = 0x11,
		.rip = 0x22,
		.rsp = 0x33,
		.ss = 0x44,
	};
	TEST_CHECK(x86_crash_slot_publish(&slot, &first));
	TEST_CHECK(x86_crash_slot_snapshot(&slot, &record));
	TEST_CHECK(x86_crash_slot_snapshot_state(&slot, &record)
		== X86_CRASH_SLOT_COMMITTED);
	TEST_CHECK(memcmp(&record, &first, sizeof(first)) == 0);
	TEST_CHECK(!x86_crash_slot_publish(&slot, &(x86_crash_record_t) {
		.source = X86_CRASH_SOURCE_PANIC,
	}));
	TEST_CHECK(x86_crash_slot_snapshot(&slot, &record)
		&& record.source == X86_CRASH_SOURCE_IST);

	slot = (x86_crash_slot_t) {.begin_commit = 1, .end_commit = 1};
	TEST_CHECK(!x86_crash_slot_snapshot(&slot, &record));
	TEST_CHECK(x86_crash_slot_snapshot_state(&slot, &record)
		== X86_CRASH_SLOT_ACTIVE);
	slot = (x86_crash_slot_t) {.begin_commit = 2, .end_commit = 1};
	TEST_CHECK(!x86_crash_slot_snapshot(&slot, &record));
	TEST_CHECK(x86_crash_slot_snapshot_state(&slot, &record)
		== X86_CRASH_SLOT_ACTIVE);

	slot = (x86_crash_slot_t) {0};
	publish_context_t contexts[8] = {0};
	pthread_t writers[TEST_ARRAY_SIZE(contexts)];
	for(size_t i = 0; i < TEST_ARRAY_SIZE(contexts); ++i) {
		contexts[i].slot = &slot;
		contexts[i].record.source = X86_CRASH_SOURCE_EXCEPTION;
		contexts[i].record.apic_id = i;
		TEST_CHECK(pthread_create(&writers[i], NULL, publish_crash,
			&contexts[i]) == 0);
	}
	for(size_t i = 0; i < TEST_ARRAY_SIZE(writers); ++i)
		TEST_CHECK(pthread_join(writers[i], NULL) == 0);
	size_t winners = 0;
	for(size_t i = 0; i < TEST_ARRAY_SIZE(contexts); ++i)
		winners += contexts[i].published;
	TEST_CHECK(winners == 1 && x86_crash_slot_snapshot(&slot, &record));
	return true;
}
