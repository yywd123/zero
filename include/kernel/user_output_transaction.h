#pragma once

#include <kernel/address_space.h>

#define USER_OUTPUT_TRANSACTION_MAX_SIZE 4096U
#define USER_OUTPUT_TRANSACTION_MAX_PAGES 2U
#define USER_OUTPUT_TRANSACTION_PUBLISHED_MAP_SIZE \
	(USER_OUTPUT_TRANSACTION_MAX_SIZE / 8U)

typedef enum user_output_transaction_state {
	USER_OUTPUT_TRANSACTION_EMPTY = 0,
	USER_OUTPUT_TRANSACTION_PREPARED,
	USER_OUTPUT_TRANSACTION_PUBLISHED,
	USER_OUTPUT_TRANSACTION_RELEASED,
} user_output_transaction_state_t;

typedef struct user_output_transaction_page {
	uintptr_t kernel_address;
	size_t offset;
	size_t length;
} user_output_transaction_page_t;

typedef struct user_output_transaction {
	address_space_user_range_reservation_t reservation;
	user_output_transaction_page_t pages[USER_OUTPUT_TRANSACTION_MAX_PAGES];
	uint32_t page_count;
	size_t prepared_size;
	size_t published_size;
	uint8_t published_map[USER_OUTPUT_TRANSACTION_PUBLISHED_MAP_SIZE];
	user_output_transaction_state_t state;
} user_output_transaction_t;

int user_output_transaction_prepare(user_output_transaction_t *transaction,
	address_space_t *address_space, uintptr_t user_address, size_t size);
void user_output_transaction_publish(user_output_transaction_t *transaction,
	const void *source, size_t size);
void user_output_transaction_publish_span(user_output_transaction_t *transaction,
	size_t offset, const void *source, size_t size);
void user_output_transaction_finalize(user_output_transaction_t *transaction);
void user_output_transaction_release(user_output_transaction_t *transaction);

#ifdef ZERO_HOST_TEST
typedef struct user_output_transaction_test_backend {
	int (*prepare)(user_output_transaction_t *transaction,
		address_space_t *address_space, uintptr_t user_address, size_t size);
	void (*publish_span)(user_output_transaction_t *transaction, size_t offset,
		const void *source, size_t size);
	void (*finalize)(user_output_transaction_t *transaction);
	void (*release)(user_output_transaction_t *transaction);
	void (*misuse)(const char *reason);
} user_output_transaction_test_backend_t;
void user_output_transaction_set_test_backend(
	const user_output_transaction_test_backend_t *backend);
#endif
