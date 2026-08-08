#include <setjmp.h>
#include <string.h>

#include <kernel/user_output_transaction.h>

#include "test.h"

typedef enum output_prepare_mode {
	OUTPUT_PREPARE_OK,
	OUTPUT_PREPARE_READONLY,
	OUTPUT_PREPARE_UNMAPPED,
	OUTPUT_PREPARE_NON_RAM,
	OUTPUT_PREPARE_PARTIAL,
} output_prepare_mode_t;

static alignas(4096) uint8_t output_memory[8192];
static uint8_t source_memory[USER_OUTPUT_TRANSACTION_MAX_SIZE];
static output_prepare_mode_t prepare_mode;
static bool backend_active;
static uint32_t release_calls;
static jmp_buf misuse_jump;
static bool misuse_expected;
static const char *misuse_reason;
static char ordering[8];
static size_t ordering_length;
static bool ordering_valid;

static int output_prepare(user_output_transaction_t *transaction,
		address_space_t *address_space, uintptr_t user_address, size_t size) {
	(void)address_space;
	if(prepare_mode == OUTPUT_PREPARE_READONLY) return -EFAULT;
	if(prepare_mode == OUTPUT_PREPARE_UNMAPPED) return -EFAULT;
	if(prepare_mode == OUTPUT_PREPARE_NON_RAM) return -EPERM;
	backend_active = true;
	if(prepare_mode == OUTPUT_PREPARE_PARTIAL) return -EIO;

	uintptr_t current = user_address;
	size_t remaining = size;
	while(remaining != 0) {
		size_t page_remaining = MEM_4K - (current & MEM_4KMASK);
		size_t chunk = remaining < page_remaining ? remaining : page_remaining;
		transaction->pages[transaction->page_count++]
			= (user_output_transaction_page_t) {
				.kernel_address = current,
				.offset = size - remaining,
				.length = chunk,
			};
		current += chunk;
		remaining -= chunk;
	}
	return 0;
}

static void output_release(user_output_transaction_t *transaction) {
	(void)transaction;
	backend_active = false;
	release_calls++;
}

static void output_misuse(const char *reason) {
	misuse_reason = reason;
	if(misuse_expected) longjmp(misuse_jump, 1);
}

static bool expect_misuse(void (*operation)(void *), void *context) {
	misuse_expected = true;
	misuse_reason = NULL;
	if(setjmp(misuse_jump) == 0) {
		operation(context);
		misuse_expected = false;
		return false;
	}
	misuse_expected = false;
	return misuse_reason != NULL;
}

static void fill_source(void) {
	for(size_t i = 0; i < sizeof(source_memory); i++)
		source_memory[i] = (uint8_t)(i * 37U + 11U);
}

static void reset_backend(output_prepare_mode_t mode) {
	prepare_mode = mode;
	backend_active = false;
	release_calls = 0;
	ordering_length = 0;
	ordering_valid = true;
	memset(ordering, 0, sizeof(ordering));
	const user_output_transaction_test_backend_t backend = {
		.prepare = output_prepare,
		.release = output_release,
		.misuse = output_misuse,
	};
	user_output_transaction_set_test_backend(&backend);
}

static bool physical_span_tests(void) {
	address_space_t address_space = {0};
	user_output_transaction_t transaction = {0};
	fill_source();

	reset_backend(OUTPUT_PREPARE_OK);
	memset(output_memory, 0xa5, sizeof(output_memory));
	TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
		(uintptr_t)&output_memory[128], 64) == 0);
	TEST_CHECK(transaction.state == USER_OUTPUT_TRANSACTION_PREPARED
		&& transaction.prepared_size == 64 && transaction.page_count == 1);
	user_output_transaction_publish(&transaction, source_memory, 64);
	TEST_CHECK(transaction.state == USER_OUTPUT_TRANSACTION_PUBLISHED
		&& memcmp(&output_memory[128], source_memory, 64) == 0);
	user_output_transaction_release(&transaction);
	TEST_CHECK(transaction.state == USER_OUTPUT_TRANSACTION_RELEASED
		&& !backend_active && release_calls == 1);

	transaction = (user_output_transaction_t){0};
	memset(output_memory, 0xa5, sizeof(output_memory));
	TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
		(uintptr_t)&output_memory[MEM_4K - 7], 23) == 0
		&& transaction.page_count == 2);
	user_output_transaction_publish(&transaction, source_memory, 23);
	TEST_CHECK(memcmp(&output_memory[MEM_4K - 7], source_memory, 23) == 0);
	user_output_transaction_release(&transaction);

	transaction = (user_output_transaction_t){0};
	memset(output_memory, 0xa5, sizeof(output_memory));
	TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
		(uintptr_t)output_memory, USER_OUTPUT_TRANSACTION_MAX_SIZE) == 0
		&& transaction.prepared_size == USER_OUTPUT_TRANSACTION_MAX_SIZE
		&& transaction.page_count == 1);
	user_output_transaction_publish(&transaction, source_memory,
		USER_OUTPUT_TRANSACTION_MAX_SIZE);
	TEST_CHECK(memcmp(output_memory, source_memory,
		USER_OUTPUT_TRANSACTION_MAX_SIZE) == 0);
	user_output_transaction_release(&transaction);

	transaction = (user_output_transaction_t){0};
	memset(output_memory, 0xa5, sizeof(output_memory));
	TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
		(uintptr_t)&output_memory[MEM_4K - 8], 32) == 0);
	user_output_transaction_publish_span(&transaction, 0, source_memory, 4);
	user_output_transaction_publish_span(&transaction, 16, source_memory + 16, 8);
	TEST_CHECK(memcmp(&output_memory[MEM_4K - 8], source_memory, 4) == 0
		&& memcmp(&output_memory[MEM_4K + 8], source_memory + 16, 8) == 0);
	for(size_t i = 4; i < 16; i++)
		TEST_CHECK(output_memory[MEM_4K - 8 + i] == 0xa5);
	user_output_transaction_finalize(&transaction);
	user_output_transaction_release(&transaction);
	return true;
}

static bool prepare_failure_tests(void) {
	address_space_t address_space = {0};
	user_output_transaction_t invalid = {0};
	reset_backend(OUTPUT_PREPARE_OK);
	TEST_CHECK(user_output_transaction_prepare(&invalid, &address_space,
		(uintptr_t)output_memory, 0) == -EINVAL
		&& invalid.state == USER_OUTPUT_TRANSACTION_EMPTY);
	user_output_transaction_release(&invalid);
	TEST_CHECK(user_output_transaction_prepare(&invalid, &address_space,
		(uintptr_t)output_memory, USER_OUTPUT_TRANSACTION_MAX_SIZE + 1U) == -EINVAL
		&& invalid.state == USER_OUTPUT_TRANSACTION_EMPTY);
	user_output_transaction_release(&invalid);
	TEST_CHECK(release_calls == 0);

	const output_prepare_mode_t modes[] = {
		OUTPUT_PREPARE_READONLY,
		OUTPUT_PREPARE_UNMAPPED,
		OUTPUT_PREPARE_NON_RAM,
		OUTPUT_PREPARE_PARTIAL,
	};
	const int errors[] = {-EFAULT, -EFAULT, -EPERM, -EIO};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(modes); i++) {
		user_output_transaction_t transaction = {0};
		reset_backend(modes[i]);
		TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
			(uintptr_t)output_memory, 16) == errors[i]);
		TEST_CHECK(transaction.state == USER_OUTPUT_TRANSACTION_EMPTY
			&& !backend_active && release_calls == 1);
		user_output_transaction_release(&transaction);
		TEST_CHECK(release_calls == 1);
	}
	user_output_transaction_t empty = {0};
	user_output_transaction_release(&empty);
	TEST_CHECK(empty.state == USER_OUTPUT_TRANSACTION_EMPTY);
	return true;
}

typedef struct span_operation {
	user_output_transaction_t *transaction;
	size_t offset;
	size_t size;
} span_operation_t;

static void publish_span_operation(void *opaque) {
	span_operation_t *operation = opaque;
	user_output_transaction_publish_span(operation->transaction,
		operation->offset, source_memory, operation->size);
}

static void finalize_operation(void *opaque) {
	user_output_transaction_finalize(opaque);
}

static void full_publish_operation(void *opaque) {
	user_output_transaction_t *transaction = opaque;
	user_output_transaction_publish(transaction, source_memory,
		transaction->prepared_size);
}

static void release_operation(void *opaque) {
	user_output_transaction_release(opaque);
}

static bool misuse_tests(void) {
	address_space_t address_space = {0};
	user_output_transaction_t transaction = {0};
	reset_backend(OUTPUT_PREPARE_OK);
	TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
		(uintptr_t)output_memory, 32) == 0);
	span_operation_t duplicate = {&transaction, 0, 4};
	user_output_transaction_publish_span(&transaction, 0, source_memory, 4);
	TEST_CHECK(expect_misuse(publish_span_operation, &duplicate));
	span_operation_t overlap = {&transaction, 2, 4};
	TEST_CHECK(expect_misuse(publish_span_operation, &overlap));
	span_operation_t out_of_range = {&transaction, 31, 2};
	TEST_CHECK(expect_misuse(publish_span_operation, &out_of_range));
	TEST_CHECK(expect_misuse(release_operation, &transaction));
	user_output_transaction_finalize(&transaction);
	TEST_CHECK(expect_misuse(finalize_operation, &transaction));
	TEST_CHECK(expect_misuse(full_publish_operation, &transaction));
	user_output_transaction_release(&transaction);
	TEST_CHECK(expect_misuse(release_operation, &transaction));

	transaction = (user_output_transaction_t){0};
	TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
		(uintptr_t)output_memory, 16) == 0);
	TEST_CHECK(expect_misuse(finalize_operation, &transaction));
	user_output_transaction_release(&transaction);
	return true;
}

static void ordering_publish_span(user_output_transaction_t *transaction,
		size_t offset, const void *source, size_t size) {
	if(transaction->state != USER_OUTPUT_TRANSACTION_PREPARED)
		ordering_valid = false;
	ordering[ordering_length++] = 'W';
	memcpy((void *)(transaction->pages[0].kernel_address + offset), source, size);
}

static void ordering_finalize(user_output_transaction_t *transaction) {
	if(transaction->state != USER_OUTPUT_TRANSACTION_PUBLISHED)
		ordering_valid = false;
	ordering[ordering_length++] = 'F';
}

static void ordering_release(user_output_transaction_t *transaction) {
	if(transaction->state != USER_OUTPUT_TRANSACTION_PUBLISHED)
		ordering_valid = false;
	ordering[ordering_length++] = 'R';
	backend_active = false;
	release_calls++;
}

static bool ordering_test(void) {
	address_space_t address_space = {0};
	user_output_transaction_t transaction = {0};
	reset_backend(OUTPUT_PREPARE_OK);
	const user_output_transaction_test_backend_t backend = {
		.prepare = output_prepare,
		.publish_span = ordering_publish_span,
		.finalize = ordering_finalize,
		.release = ordering_release,
		.misuse = output_misuse,
	};
	user_output_transaction_set_test_backend(&backend);
	TEST_CHECK(user_output_transaction_prepare(&transaction, &address_space,
		(uintptr_t)output_memory, 32) == 0);
	user_output_transaction_publish_span(&transaction, 0, source_memory, 4);
	user_output_transaction_publish_span(&transaction, 16, source_memory + 16, 4);
	user_output_transaction_finalize(&transaction);
	user_output_transaction_release(&transaction);
	TEST_CHECK(ordering_valid && ordering_length == 4
		&& memcmp(ordering, "WWFR", 4) == 0);
	return true;
}

bool user_output_transaction_test(void) {
	bool result = physical_span_tests() && prepare_failure_tests()
		&& misuse_tests() && ordering_test();
	user_output_transaction_set_test_backend(NULL);
	return result;
}
