#include <drv/early_serial.h>

#include <kernel/io.h>

#include <stdint.h>

#define REG_TxRxDATA (0)
#define REG_BAUD_RATE_LO (0)	//	DLAB设置为1时
#define REG_BAUD_RATE_HI (1)	//	DLAB设置为1时
#define REG_FIFO_INTR_STATE (2)
#define REG_LINE_CONTROL (3)
#define REG_MODEM_CONTROL (4)
#define REG_LINE_STATUS (5)

#define LINECTL_DATABITS(n) ((n) - 5)	//	n属于[5, 8]
#define LINECTL_DLAB BIT(7)

#define FIFO_CONTROL_ENABLE BIT(0)
#define FIFO_CONTROL_CLEAR_RX BIT(1)
#define FIFO_CONTROL_CLEAR_TX BIT(2)

#define MODEMCTL_DATA_TERMINAL_READY BIT(0)
#define MODEMCTL_REQUEST_TO_SEND BIT(1)

#define LINE_STATUS_ABLE_TO_Tx BIT(5)
#define SERIAL_TX_SPIN_LIMIT 100000U

#define SERIAL_PORT 0x3f8
#define SERIAL_BAUDRATE 115200

static_assert((115200 / SERIAL_BAUDRATE) != 0);
static_assert((115200 / SERIAL_BAUDRATE) <= UINT16_MAX);

static void serial_configure(void) {
	uint32_t divisor = 115200 / SERIAL_BAUDRATE;

	io_write8(SERIAL_PORT + REG_LINE_CONTROL, 0);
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

static bool serial_write_byte_with_budget(uint8_t byte, uint32_t *budget_spins) {
	while((io_read8(SERIAL_PORT + REG_LINE_STATUS) & LINE_STATUS_ABLE_TO_Tx) == 0) {
		if(*budget_spins == 0) return false;
		--*budget_spins;
		asm volatile("pause");
	}
	io_write8(SERIAL_PORT, byte);
	return true;
}

void early_serial_emergency_write(const char *data, size_t length) {
	if(!data) return;
	uint32_t spins = SERIAL_TX_SPIN_LIMIT;
	for(size_t i = 0; i < length; i++) {
		if(data[i] == '\n' && !serial_write_byte_with_budget('\r', &spins)) return;
		if(!serial_write_byte_with_budget((uint8_t)data[i], &spins)) return;
	}
}
