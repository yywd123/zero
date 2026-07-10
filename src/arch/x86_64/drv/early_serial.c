#include <drv/early_serial.h>

#include <kernel/console.h>
#include <kernel/io.h>

#include <utils/lock.h>

#include <third-party/nanoprintf.h>

static uint16_t serial_port = 0;
static uint32_t serial_baudrate = 0;

void serial_init(uint16_t port, uint32_t baudrate) {
	if(115200 % baudrate) {
		return;
	}

	uint32_t divisor = 115200 / baudrate;

	//  关中断
	io_write8(port + 1, 0x00);

	//  设置波特率除数
	io_write8(port + 3, 0x80);
	io_write8(port + 0, divisor & 0xff);
	io_write8(port + 1, (divisor >> 8) & 0xff);

	io_write8(port + 3, 0x03);	//  设置连接参数(8N1)
	io_write8(port + 2, 0xc7);	//  启用带14字节缓冲的FIFO

	//  测试端口能否收发数据
	io_write8(port + 4, 0x1b);

	io_write8(port, 0x12);
	if(io_read8(port) != 0x12) {
		return;
	}

	io_write8(port + 4, 0x0b);

	serial_port = port;
	serial_baudrate = baudrate;
}

static void serial_write_byte(uint8_t byte) {
	if(serial_port == 0) {
		return;
	}

	while((io_read8(serial_port + 5) & 0x20) == 0);
	io_write8(serial_port, byte);
}

static void early_console_putc(char c) {
	if (c == '\n')
		serial_write_byte('\r');
	serial_write_byte((uint8_t)c);
}

static int early_console_getc(void) {
	if (serial_port == 0) return -1;
	if ((io_read8(serial_port + 5) & 1) == 0) return -1;
	return io_read8(serial_port);
}

static console_t early_serial_console = {
	.name = "early_serial",
	.putc = early_console_putc,
	.getc = early_console_getc,
	.lock = {0},
};

void early_serial_register(void) {
	serial_init(0x3f8, 115200);

	console_register(&early_serial_console);
}

void early_serial_unregister(void) {
	console_unregister(&early_serial_console);
}

void early_serial_reset(void) {
	if (serial_port == 0)
		return;

	io_write8(serial_port + 1, 0x00);
	io_write8(serial_port + 3, 0x00);
	io_write8(serial_port + 4, 0x00);
}