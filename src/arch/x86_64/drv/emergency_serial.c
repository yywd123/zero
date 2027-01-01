/*
 * 终态串口：只在 kernel terminal state（fatal/panic/dump）抢占 COM1 并输出。
 * 正常启动不配置、不写入；seize 之前的写入一律返回失败，所以运行期这个端口
 * 不属于内核，用户态可以持有它。
 */
#include <drv/emergency_serial.h>

#include <kernel/io.h>
#include <kernel/integration_test.h>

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

#define LINE_STATUS_DATA_READY BIT(0)
#define LINE_STATUS_ABLE_TO_Tx BIT(5)
#define LINE_STATUS_TRANSMITTER_EMPTY BIT(6)
#define SERIAL_DUMP_BYTE_LIMIT (384U * 1024U)
#define SERIAL_DUMP_POLL_LIMIT (2U * 1024U * 1024U)
#define SERIAL_FLUSH_POLL_LIMIT 100000U

#define SERIAL_PORT 0x3f8
#define SERIAL_BAUDRATE 115200

static_assert((115200 / SERIAL_BAUDRATE) != 0);
static_assert((115200 / SERIAL_BAUDRATE) <= UINT16_MAX);

typedef struct serial_dump_budget {
	uint32_t bytes_remaining;
	uint32_t polls_remaining;
	emergency_serial_status_t status;
	bool force_busy;
} serial_dump_budget_t;

static serial_dump_budget_t serial_dump_budget;
/* seize 之后内核才拥有这个端口；之前一律不读，否则等于偷看用户态的 COM1。 */
static bool serial_seized;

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

void emergency_serial_terminal_seize(void) {
	serial_dump_budget = (serial_dump_budget_t) {
		.bytes_remaining = SERIAL_DUMP_BYTE_LIMIT,
		.polls_remaining = SERIAL_DUMP_POLL_LIMIT,
		.force_busy = INTEGRATION_HOOK_FAULT_ENABLED(
			INTEGRATION_TEST_INJECTION_FATAL_UART_BUSY),
	};
	serial_configure();
	serial_seized = true;
}

bool emergency_serial_try_read(uint8_t *out) {
	if(!out || !serial_seized) return false;
	if(!(io_read8(SERIAL_PORT + REG_LINE_STATUS) & LINE_STATUS_DATA_READY))
		return false;
	*out = io_read8(SERIAL_PORT);
	return true;
}

static bool serial_write_byte_with_budget(uint8_t byte) {
	if(serial_dump_budget.status != EMERGENCY_SERIAL_READY) return false;
	if(serial_dump_budget.bytes_remaining == 0) {
		serial_dump_budget.status =
			EMERGENCY_SERIAL_BYTE_BUDGET_EXHAUSTED;
		return false;
	}
	while(1) {
		if(serial_dump_budget.polls_remaining == 0) {
			serial_dump_budget.status =
				EMERGENCY_SERIAL_POLL_BUDGET_EXHAUSTED;
			return false;
		}
		serial_dump_budget.polls_remaining--;
		if(!serial_dump_budget.force_busy
				&& (io_read8(SERIAL_PORT + REG_LINE_STATUS)
					& LINE_STATUS_ABLE_TO_Tx))
			break;
		asm volatile("pause");
	}
	io_write8(SERIAL_PORT, byte);
	serial_dump_budget.bytes_remaining--;
	return true;
}

bool emergency_serial_write(const char *data, size_t length) {
	if(!data || serial_dump_budget.status != EMERGENCY_SERIAL_READY)
		return false;
	for(size_t i = 0; i < length; i++) {
		if(data[i] == '\n' && !serial_write_byte_with_budget('\r')) return false;
		if(!serial_write_byte_with_budget((uint8_t)data[i])) return false;
	}
	return true;
}

bool emergency_serial_flush(void) {
	if(!serial_seized || serial_dump_budget.status != EMERGENCY_SERIAL_READY)
		return false;
	for(uint32_t spin = 0; spin < SERIAL_FLUSH_POLL_LIMIT; spin++) {
		if(io_read8(SERIAL_PORT + REG_LINE_STATUS)
				& LINE_STATUS_TRANSMITTER_EMPTY)
			return true;
		asm volatile("pause");
	}
	return false;
}

emergency_serial_status_t emergency_serial_status(void) {
	return serial_dump_budget.status;
}
