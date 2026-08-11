#include <drv/early_serial.h>

#include <kernel/console.h>
#include <kernel/io.h>

#include <stdint.h>
#include <utils/lock.h>
#include <utils/debug.h>

#include <third-party/nanoprintf.h>

#define REG_TxRxDATA (0)
#define REG_INTR_ENABLE (1)
#define REG_BAUD_RATE_LO (0)	//	DLAB设置为1时
#define REG_BAUD_RATE_HI (1)	//	DLAB设置为1时
#define REG_FIFO_INTR_STATE (2)
#define REG_LINE_CONTROL (3)
#define REG_MODEM_CONTROL (4)
#define REG_LINE_STATUS (5)
#define REG_MODEM_STATUS (6)

#define LINECTL_DATABITS(n) ((n) - 5)	//	n属于[5, 8]
#define LINECTL_TWO_STOP_BITS BIT(2)
#define LINECTL_DLAB BIT(7)

#define FIFO_CONTROL_ENABLE BIT(0)
#define FIFO_CONTROL_CLEAR_RX BIT(1)
#define FIFO_CONTROL_CLEAR_TX BIT(2)

#define MODEMCTL_DATA_TERMINAL_READY BIT(0)
#define MODEMCTL_REQUEST_TO_SEND BIT(1)
#define MODEMCTL_LOOP BIT(4)

#define LINE_STATUS_Rx_DATA_READY BIT(0)
#define LINE_STATUS_ABLE_TO_Tx BIT(5)
#define SERIAL_TX_SPIN_LIMIT 100000U

#define SERIAL_PORT 0x3f8
#define SERIAL_BAUDRATE 115200

static_assert((115200 / SERIAL_BAUDRATE) != 0);
static_assert((115200 / SERIAL_BAUDRATE) <= UINT16_MAX);

static void serial_configure(void) {
	uint32_t divisor = 115200 / SERIAL_BAUDRATE;

	io_write8(SERIAL_PORT + REG_LINE_CONTROL, 0);
	io_write8(SERIAL_PORT + REG_INTR_ENABLE, 0);
	io_write8(SERIAL_PORT + REG_LINE_CONTROL, LINECTL_DLAB);
	io_write8(SERIAL_PORT + REG_BAUD_RATE_LO, divisor & 0xff);
	io_write8(SERIAL_PORT + REG_BAUD_RATE_HI, (divisor >> 8) & 0xff);
	io_write8(SERIAL_PORT + REG_LINE_CONTROL, LINECTL_DATABITS(8));
	io_write8(SERIAL_PORT + REG_FIFO_INTR_STATE,
		FIFO_CONTROL_ENABLE | FIFO_CONTROL_CLEAR_RX | FIFO_CONTROL_CLEAR_TX);
	io_write8(SERIAL_PORT + REG_MODEM_CONTROL,
		MODEMCTL_DATA_TERMINAL_READY | MODEMCTL_REQUEST_TO_SEND);
}

void early_serial_terminal_seize(void) {
	serial_configure();
}

void early_serial_init(void) {
	serial_configure();

	//  测试端口能否收发数据
	io_write8(SERIAL_PORT + REG_MODEM_CONTROL, MODEMCTL_REQUEST_TO_SEND | MODEMCTL_LOOP);

	uint8_t test_val = 0x12;
	io_write8(SERIAL_PORT + REG_TxRxDATA, test_val);
	if(io_read8(SERIAL_PORT + REG_TxRxDATA) != test_val) {
		return;
	}

	serial_configure();
}

static bool serial_write_byte_with_budget(uint8_t byte, uint32_t *budget_spins) {
	while((io_read8(SERIAL_PORT + REG_LINE_STATUS) & LINE_STATUS_ABLE_TO_Tx) == 0) {
		if(*budget_spins == 0) return false;
		--*budget_spins;
		asm volatile("pause");
	}
	io_write8(SERIAL_PORT, byte);
	return true;
}

static bool serial_write_byte(uint8_t byte) {
	uint32_t budget = SERIAL_TX_SPIN_LIMIT;
	return serial_write_byte_with_budget(byte, &budget);
}

void early_serial_emergency_write(const char *data, size_t length) {
	if(!data) return;
	uint32_t spins = SERIAL_TX_SPIN_LIMIT;
	for(size_t i = 0; i < length; i++) {
		if(data[i] == '\n' && !serial_write_byte_with_budget('\r', &spins)) return;
		if(!serial_write_byte_with_budget((uint8_t)data[i], &spins)) return;
	}
}

static void early_console_putc(char c) {
	if(c == '\n' && !serial_write_byte('\r')) return;
	(void)serial_write_byte((uint8_t)c);
}

static void early_console_write(const char *data, size_t length) {
	for(size_t i = 0; i < length; ++i) {
		if(data[i] == '\n' && !serial_write_byte('\r')) return;
		if(!serial_write_byte((uint8_t)data[i])) return;
	}
}

static int early_console_getc(void) {
	if ((io_read8(SERIAL_PORT + REG_LINE_STATUS) & LINE_STATUS_Rx_DATA_READY) == 0) return -1;

	return io_read8(SERIAL_PORT);
}

static console_t early_serial_console = {
	.name = "early_serial",
	.putc = early_console_putc,
	.write = early_console_write,
	.getc = early_console_getc,
	.lock = {0},
};

void early_serial_register(void) {
	if(console_register(&early_serial_console) != 0)
		panic("serial: console registration failed");
}

void early_serial_unregister(void) {
	console_unregister(&early_serial_console);
}

void early_serial_reset(void) {
	io_write8(SERIAL_PORT + 1, 0x00);
	io_write8(SERIAL_PORT + 3, 0x00);
	io_write8(SERIAL_PORT + 4, 0x00);
}
