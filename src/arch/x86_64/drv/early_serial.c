#include <drv/early_serial.h>

#include <kernel/console.h>
#include <kernel/io.h>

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

static uint16_t serial_port = 0;
static uint32_t serial_baudrate = 0;

void serial_init(uint16_t port, uint32_t baudrate) {
	if(baudrate == 0 || 115200 % baudrate) {
		return;
	}

	uint32_t divisor = 115200 / baudrate;
	if(divisor == 0 || divisor > UINT16_MAX) return;

	//  关中断
	io_write8(port + REG_LINE_CONTROL, 0);
	io_write8(port + REG_INTR_ENABLE, 0);

	//  设置波特率除数
	io_write8(port + REG_LINE_CONTROL, LINECTL_DLAB);
	io_write8(port + REG_BAUD_RATE_LO, divisor & 0xff);
	io_write8(port + REG_BAUD_RATE_HI, (divisor >> 8) & 0xff);

	io_write8(port + REG_LINE_CONTROL, LINECTL_DATABITS(8));	//  8N1
	io_write8(port + REG_FIFO_INTR_STATE,
		FIFO_CONTROL_ENABLE | FIFO_CONTROL_CLEAR_RX | FIFO_CONTROL_CLEAR_TX);

	//  测试端口能否收发数据
	io_write8(port + REG_MODEM_CONTROL, MODEMCTL_REQUEST_TO_SEND | MODEMCTL_LOOP);

	uint8_t test_val = 0x12;
	io_write8(port + REG_TxRxDATA, test_val);
	if(io_read8(port + REG_TxRxDATA) != test_val) {
		return;
	}

	io_write8(port + REG_MODEM_CONTROL,
		MODEMCTL_DATA_TERMINAL_READY | MODEMCTL_REQUEST_TO_SEND);

	serial_port = port;
	serial_baudrate = baudrate;
}

static bool serial_write_byte_budget(uint8_t byte, uint32_t *spins) {
	if(serial_port == 0) {
		return false;
	}

	while((io_read8(serial_port + REG_LINE_STATUS) & LINE_STATUS_ABLE_TO_Tx) == 0) {
		if(*spins == 0) return false;
		--*spins;
		asm volatile("pause");
	}
	io_write8(serial_port, byte);
	return true;
}

static bool serial_write_byte(uint8_t byte) {
	if(serial_port == 0) return false;
	while((io_read8(serial_port + REG_LINE_STATUS) & LINE_STATUS_ABLE_TO_Tx) == 0)
		asm volatile("pause");
	io_write8(serial_port, byte);
	return true;
}

void early_serial_emergency_write(const char *data, size_t length) {
	if(!data) return;
	uint32_t spins = SERIAL_TX_SPIN_LIMIT;
	for(size_t i = 0; i < length; i++) {
		if(data[i] == '\n' && !serial_write_byte_budget('\r', &spins)) return;
		if(!serial_write_byte_budget((uint8_t)data[i], &spins)) return;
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
	if (serial_port == 0) return -1;
	if ((io_read8(serial_port + REG_LINE_STATUS) & LINE_STATUS_Rx_DATA_READY) == 0) return -1;

	return io_read8(serial_port);
}

static console_t early_serial_console = {
	.name = "early_serial",
	.putc = early_console_putc,
	.write = early_console_write,
	.getc = early_console_getc,
	.lock = {0},
};

void early_serial_register(void) {
	serial_init(0x3f8, 115200);

	if(console_register(&early_serial_console) != 0)
		panic("serial: console registration failed");
}

void early_serial_unregister(void) {
	(void)console_unregister(&early_serial_console);
}

void early_serial_reset(void) {
	if (serial_port == 0)
		return;

	io_write8(serial_port + 1, 0x00);
	io_write8(serial_port + 3, 0x00);
	io_write8(serial_port + 4, 0x00);
}
