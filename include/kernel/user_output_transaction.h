#pragma once

#include <kernel/address_space.h>

#define USER_OUTPUT_TRANSACTION_MAX_SIZE 4096U
#define USER_OUTPUT_TRANSACTION_MAX_PAGES 2U

typedef struct user_output_transaction_page {
	uintptr_t kernel_address;
	size_t offset;
	size_t length;
} user_output_transaction_page_t;

typedef struct user_output_transaction {
	address_space_user_range_reservation_t reservation;
	user_output_transaction_page_t pages[USER_OUTPUT_TRANSACTION_MAX_PAGES];
	uint32_t page_count;
	bool prepared;
} user_output_transaction_t;

int user_output_transaction_prepare(user_output_transaction_t *transaction,
	address_space_t *address_space, uintptr_t user_address, size_t size);
void user_output_transaction_publish(user_output_transaction_t *transaction,
	const void *source, size_t size);
void user_output_transaction_release(user_output_transaction_t *transaction);

#ifdef ZERO_HOST_TEST
typedef struct user_output_transaction_test_backend {
	int (*prepare)(user_output_transaction_t *transaction,
		address_space_t *address_space, uintptr_t user_address, size_t size);
	void (*publish)(user_output_transaction_t *transaction,
		const void *source, size_t size);
	void (*release)(user_output_transaction_t *transaction);
} user_output_transaction_test_backend_t;
void user_output_transaction_set_test_backend(
	const user_output_transaction_test_backend_t *backend);
#endif
