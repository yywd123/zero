#include <kernel/log.h>
#include <kernel/console.h>
#include <kernel/clocksource.h>

#include <utils/lock.h>
#include <utils/atomic.h>
#include <utils/memutils.h>

#include <third-party/nanoprintf.h>

#define LOG_BUF_SIZE (32 * 1024)
#define PRINTK_BUF_SIZE 512
#define PRINTK_TIMESTAMP_SIZE 32
#define PRINTK_OUTPUT_SIZE \
	(PRINTK_BUF_SIZE * (PRINTK_TIMESTAMP_SIZE + 1))

static char log_buf[LOG_BUF_SIZE] __attribute__((aligned(64)));
static uint32_t log_head = 0;
static uint32_t nr_rotated = 0;
static irq_spinlock_t log_lock = {0};
static irq_spinlock_t log_output_lock = {0};
static char log_flush_buf[LOG_BUF_SIZE] __attribute__((aligned(64)));
static uint32_t log_flush_active;
static char printk_output_buf[PRINTK_OUTPUT_SIZE] __attribute__((aligned(64)));
static bool printk_line_start = true;

static void ringbuf_write(const char *data, int len) {
	for (int i = 0; i < len; i++) {
		log_buf[log_head] = data[i];
		log_head = (log_head + 1) % LOG_BUF_SIZE;
		if (log_head == 0)
			++nr_rotated;
	}
}

static void console_write(console_t *con, const char *data, size_t length) {
	if(!raw_spinlock_try_acquire(&con->lock)) return;
	if(con->write) {
		con->write(data, length);
	} else {
		for(size_t i = 0; i < length; ++i) con->putc(data[i]);
	}
	raw_spinlock_release(&con->lock);
}

static size_t ringbuf_snapshot(void) {
	irq_flags_t irq_flags = irq_spinlock_acquire(&log_lock);
	size_t length = 0;
	if(nr_rotated > 0) {
		length = LOG_BUF_SIZE - log_head;
		memcpy(log_flush_buf, log_buf + log_head, length);
	}
	memcpy(log_flush_buf + length, log_buf, log_head);
	length += log_head;
	irq_spinlock_release(&log_lock, irq_flags);
	return length;
}

static bool log_flush_begin(void) {
	uint32_t expected = 0;
	while(!atomic_compare_exchange_weak(&log_flush_active, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		if(expected != 0) return false;
	}
	return true;
}

static void log_flush_end(void) {
	atomic_store(&log_flush_active, 0, ATOMIC_RELEASE);
}

void log_flush(void) {
	if(!log_flush_begin()) return;
	irq_flags_t output_flags = irq_spinlock_acquire(&log_output_lock);
	console_t *consoles[CONSOLE_SNAPSHOT_CAPACITY];
	size_t count = console_snapshot(consoles, CONSOLE_SNAPSHOT_CAPACITY);
	size_t length = ringbuf_snapshot();
	for(size_t i = 0; i < count; ++i) {
		console_write(consoles[i], log_flush_buf, length);
		console_release(consoles[i]);
	}
	irq_spinlock_release(&log_output_lock, output_flags);
	log_flush_end();
}

int printk(const char *fmt, ...) {
	char buf[PRINTK_BUF_SIZE];

	va_list args;
	va_start(args, fmt);
	int n = npf_vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);

	if (n <= 0) return n;
	if ((size_t)n >= sizeof(buf)) n = sizeof(buf) - 1;

	irq_flags_t output_flags = irq_spinlock_acquire(&log_output_lock);
	uint64_t now_ns = clocksource_ns();
	size_t output_length = 0;
	for(int i = 0; i < n; ++i) {
		if(printk_line_start) {
			int prefix_length = npf_snprintf(printk_output_buf + output_length,
				sizeof(printk_output_buf) - output_length, "[%5lu.%06lu] ",
				now_ns / 1000000000, (now_ns / 1000) % 1000000);
			if(prefix_length > 0) output_length += (size_t)prefix_length;
			printk_line_start = false;
		}
		printk_output_buf[output_length++] = buf[i];
		if(buf[i] == '\n') printk_line_start = true;
	}

	irq_flags_t irq_flags = irq_spinlock_acquire(&log_lock);
	ringbuf_write(printk_output_buf, (int)output_length);
	irq_spinlock_release(&log_lock, irq_flags);

	console_t *consoles[CONSOLE_SNAPSHOT_CAPACITY];
	size_t count = console_snapshot(consoles, CONSOLE_SNAPSHOT_CAPACITY);
	for(size_t i = 0; i < count; ++i) {
		console_write(consoles[i], printk_output_buf, output_length);
		console_release(consoles[i]);
	}
	irq_spinlock_release(&log_output_lock, output_flags);

	return n;
}
