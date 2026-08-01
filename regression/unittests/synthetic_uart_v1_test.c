#include <string.h>

#include <zero/device_v1/synthetic_uart.h>

#include "test.h"

enum uart_test_operation_type {
	UART_TEST_WRITE,
	UART_TEST_READ,
	UART_TEST_ARM,
	UART_TEST_MASK,
};

typedef struct uart_test_operation {
	uint32_t type;
	uint32_t offset;
	uint32_t value;
} uart_test_operation_t;

typedef struct uart_test_backend {
	uart_test_operation_t operations[48];
	size_t operation_count;
	size_t fail_at;
} uart_test_backend_t;

static int64_t uart_test_record(uart_test_backend_t *backend, uint32_t type,
		uint32_t offset, uint32_t value) {
	backend->operations[backend->operation_count++] =
		(uart_test_operation_t){type, offset, value};
	return backend->operation_count == backend->fail_at ? -EIO : 0;
}

static int64_t uart_test_write(void *opaque, uint64_t offset, uint32_t value) {
	return uart_test_record(opaque, UART_TEST_WRITE, (uint32_t)offset, value);
}

static int64_t uart_test_read(void *opaque, uint64_t offset) {
	return uart_test_record(opaque, UART_TEST_READ, (uint32_t)offset, 0);
}

static int64_t uart_test_arm(void *opaque) {
	return uart_test_record(opaque, UART_TEST_ARM, 0, 0);
}

static int64_t uart_test_mask(void *opaque) {
	return uart_test_record(opaque, UART_TEST_MASK, 0, 0);
}

bool synthetic_uart_v1_test(void) {
	const zero_synthetic_uart_v1_ops_t ops = {
		.pio_write = uart_test_write,
		.pio_read = uart_test_read,
		.irq_arm = uart_test_arm,
		.irq_mask = uart_test_mask,
	};
	const uart_test_operation_t neutralize[] = {
		{UART_TEST_WRITE, ZERO_UART_REG_LCR, ZERO_UART_LCR_8N1},
		{UART_TEST_WRITE, ZERO_UART_REG_IER, 0},
		{UART_TEST_WRITE, ZERO_UART_REG_MCR, 0},
		{UART_TEST_WRITE, ZERO_UART_REG_IIR_FCR, ZERO_UART_FCR_RESET},
		{UART_TEST_READ, ZERO_UART_REG_IIR_FCR, 0},
		{UART_TEST_READ, ZERO_UART_REG_LSR, 0},
		{UART_TEST_READ, ZERO_UART_REG_DATA, 0},
	};
	for(size_t fail_at = 1; fail_at <= 10; fail_at++) {
		uart_test_backend_t backend = {.fail_at = fail_at};
		TEST_CHECK(zero_synthetic_uart_v1_setup(&ops, &backend) == -EIO);
		TEST_CHECK(backend.operation_count == fail_at + 1
			+ TEST_ARRAY_SIZE(neutralize));
		TEST_CHECK(backend.operations[fail_at].type == UART_TEST_MASK);
		TEST_CHECK(memcmp(&backend.operations[fail_at + 1], neutralize,
			sizeof(neutralize)) == 0);
	}
	uart_test_backend_t backend = {0};
	TEST_CHECK(zero_synthetic_uart_v1_setup(&ops, &backend) == 0
		&& backend.operation_count == 10);
	TEST_CHECK(zero_synthetic_uart_v1_neutralize(&ops, &backend) == 0
		&& backend.operation_count == 10 + TEST_ARRAY_SIZE(neutralize));
	TEST_CHECK(memcmp(&backend.operations[10], neutralize,
		sizeof(neutralize)) == 0);
	return true;
}
