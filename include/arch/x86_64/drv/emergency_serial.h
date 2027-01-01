#pragma once

typedef enum {
	EMERGENCY_SERIAL_READY,
	EMERGENCY_SERIAL_BYTE_BUDGET_EXHAUSTED,
	EMERGENCY_SERIAL_POLL_BUDGET_EXHAUSTED,
} emergency_serial_status_t;

void emergency_serial_terminal_seize(void);
/* 终态后按需重发报告用：只读一个已到达的字节，不阻塞。
 * seize 之前返回 false —— 运行期这个端口属于用户态，内核不得偷读。 */
bool emergency_serial_try_read(uint8_t *out);
bool emergency_serial_write(const char *data, size_t length);
bool emergency_serial_flush(void);
emergency_serial_status_t emergency_serial_status(void);
