#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Device V1 UART protocol is private regression ABI"
#endif

#define ZERO_UART_REG_DATA 0U
#define ZERO_UART_REG_IER 1U
#define ZERO_UART_REG_IIR_FCR 2U
#define ZERO_UART_REG_LCR 3U
#define ZERO_UART_REG_MCR 4U
#define ZERO_UART_REG_LSR 5U

#define ZERO_UART_LCR_DLAB BIT(7)
#define ZERO_UART_LCR_8N1 3U
#define ZERO_UART_FCR_RESET 7U
#define ZERO_UART_MCR_LOOPBACK_IRQ 0x1eU
#define ZERO_UART_IER_RX_AVAILABLE BIT(0)
#define ZERO_UART_IIR_CAUSE_MASK 0x0fU
#define ZERO_UART_IIR_RX_AVAILABLE 0x04U
#define ZERO_UART_IIR_RX_TIMEOUT 0x0cU
#define ZERO_UART_LSR_DATA_READY BIT(0)

typedef struct zero_synthetic_uart_v1_ops {
	int64_t (*pio_write)(void *context, uint64_t offset, uint32_t value);
	int64_t (*pio_read)(void *context, uint64_t offset);
	int64_t (*irq_arm)(void *context);
	int64_t (*irq_mask)(void *context);
} zero_synthetic_uart_v1_ops_t;

static inline int64_t zero_synthetic_uart_v1_neutralize(
		const zero_synthetic_uart_v1_ops_t *ops, void *context) {
	int64_t first_error = ops->pio_write(context, ZERO_UART_REG_LCR,
		ZERO_UART_LCR_8N1);
	int64_t error = ops->pio_write(context, ZERO_UART_REG_IER, 0);
	if(first_error == 0) first_error = error;
	error = ops->pio_write(context, ZERO_UART_REG_MCR, 0);
	if(first_error == 0) first_error = error;
	error = ops->pio_write(context, ZERO_UART_REG_IIR_FCR, ZERO_UART_FCR_RESET);
	if(first_error == 0) first_error = error;
	error = ops->pio_read(context, ZERO_UART_REG_IIR_FCR);
	if(first_error == 0) first_error = error;
	error = ops->pio_read(context, ZERO_UART_REG_LSR);
	if(first_error == 0) first_error = error;
	error = ops->pio_read(context, ZERO_UART_REG_DATA);
	if(first_error == 0) first_error = error;
	return first_error;
}

static inline int64_t zero_synthetic_uart_v1_setup(
		const zero_synthetic_uart_v1_ops_t *ops, void *context) {
	int64_t error = ops->pio_write(context, ZERO_UART_REG_LCR,
		ZERO_UART_LCR_8N1);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_IER, 0);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_LCR,
		ZERO_UART_LCR_DLAB);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_DATA, 1);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_IER, 0);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_LCR,
		ZERO_UART_LCR_8N1);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_IIR_FCR,
		ZERO_UART_FCR_RESET);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_MCR,
		ZERO_UART_MCR_LOOPBACK_IRQ);
	if(error == 0) error = ops->pio_write(context, ZERO_UART_REG_IER,
		ZERO_UART_IER_RX_AVAILABLE);
	if(error == 0) error = ops->irq_arm(context);
	if(error == 0) return 0;
	(void)ops->irq_mask(context);
	(void)zero_synthetic_uart_v1_neutralize(ops, context);
	return error;
}
