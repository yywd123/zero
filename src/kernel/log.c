#include <kernel/log.h>
#include <kernel/console.h>

#include <utils/lock.h>

#include <third-party/nanoprintf.h>

#define LOG_BUF_SIZE (32 * 1024)

static char log_buf[LOG_BUF_SIZE] __attribute__((aligned(64)));
static uint32_t log_head;
static uint32_t nr_rotated = 0;
static spinlock_t log_lock;

static void ringbuf_write(const char *data, int len) {
	for (int i = 0; i < len; i++) {
		log_buf[log_head] = data[i];
		log_head = (log_head + 1) % LOG_BUF_SIZE;
		if (log_head == 0)
			++nr_rotated;
	}
}

static void ringbuf_dump_to(console_t *con) {
	spinlock_acquire(&con->lock);
	if (nr_rotated != 0) {
		for (uint32_t i = log_head; i < LOG_BUF_SIZE; i++)
			con->putc(log_buf[i]);
		for (uint32_t i = 0; i < log_head; i++)
			con->putc(log_buf[i]);
	} else {
		for (uint32_t i = 0; i < log_head; i++)
			con->putc(log_buf[i]);
	}
	spinlock_release(&con->lock);
}

void log_flush_to_console(console_t *con) {
	spinlock_acquire(&log_lock);

	ringbuf_dump_to(con);

	spinlock_release(&log_lock);
}

void log_flush(void) {
	spinlock_acquire(&log_lock);

	list_node_t *pos;
	list_for_each(pos, &g_console_list) {
		console_t *con = container_of(pos, console_t, node);
		ringbuf_dump_to(con);
	}

	spinlock_release(&log_lock);
}

int printk(const char *fmt, ...) {
	char buf[512];

	va_list args;
	va_start(args, fmt);
	int n = npf_vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);

	if (n <= 0) return n;
	if ((size_t)n >= sizeof(buf)) n = sizeof(buf) - 1;

	spinlock_acquire(&log_lock);
	ringbuf_write(buf, n);
	spinlock_release(&log_lock);

	console_t *con = NULL;
	list_for_each_entry(con, &g_console_list, node) {
		if (spinlock_try_acquire(&con->lock)) {
			for (int i = 0; i < n; i++)
				con->putc(buf[i]);
			spinlock_release(&con->lock);
		}
	}

	return n;
}
