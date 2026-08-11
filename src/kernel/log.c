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
static volatile uint32_t log_head = 0;
static volatile uint32_t nr_rotated = 0;
static volatile uint64_t log_commit_generation;
static volatile uint64_t log_total_bytes;
static irq_spinlock_t log_lock = {0};
static irq_spinlock_t log_output_lock = {0};
static char log_flush_buf[LOG_BUF_SIZE] __attribute__((aligned(64)));
static uint32_t log_flush_active;
static char printk_output_buf[PRINTK_OUTPUT_SIZE] __attribute__((aligned(64)));
static bool printk_line_start = true;

static void ringbuf_write(const char *data, int len) {
	uint64_t generation = atomic_load(&log_commit_generation, ATOMIC_SEQ_CST);
	atomic_store(&log_commit_generation, generation + 1, ATOMIC_SEQ_CST);
	uint32_t head = atomic_load(&log_head, ATOMIC_RELAXED);
	uint32_t rotations = atomic_load(&nr_rotated, ATOMIC_RELAXED);
	for (int i = 0; i < len; i++) {
		atomic_store(&log_buf[head], data[i], ATOMIC_RELAXED);
		head = (head + 1) % LOG_BUF_SIZE;
		if (head == 0) ++rotations;
	}
	atomic_store(&log_head, head, ATOMIC_RELAXED);
	atomic_store(&nr_rotated, rotations, ATOMIC_RELAXED);
	atomic_fetch_add(&log_total_bytes, (uint64_t)len, ATOMIC_SEQ_CST);
	atomic_store(&log_commit_generation, generation + 2, ATOMIC_SEQ_CST);
}

log_fatal_snapshot_t log_fatal_snapshot_tail(char *buffer, size_t capacity) {
	log_fatal_snapshot_t snapshot = {0};
	uint64_t generation_before = atomic_load(&log_commit_generation,
		ATOMIC_SEQ_CST);
	if(generation_before & 1) {
		snapshot.status = LOG_FATAL_SNAPSHOT_WRITER_ACTIVE;
		return snapshot;
	}

	uint32_t head = atomic_load(&log_head, ATOMIC_SEQ_CST);
	snapshot.total_bytes = atomic_load(&log_total_bytes, ATOMIC_SEQ_CST);
	snapshot.rotations = atomic_load(&nr_rotated, ATOMIC_SEQ_CST);
	snapshot.available_bytes = snapshot.total_bytes < LOG_BUF_SIZE
		? (size_t)snapshot.total_bytes : LOG_BUF_SIZE;
	snapshot.copied_bytes = snapshot.available_bytes < capacity
		? snapshot.available_bytes : capacity;
	size_t start = (head + LOG_BUF_SIZE - snapshot.copied_bytes) % LOG_BUF_SIZE;
	for(size_t i = 0; i < snapshot.copied_bytes; ++i)
		buffer[i] = atomic_load(&log_buf[(start + i) % LOG_BUF_SIZE],
			ATOMIC_RELAXED);

	uint64_t generation_after = atomic_load(&log_commit_generation,
		ATOMIC_SEQ_CST);
	if(generation_before != generation_after || (generation_after & 1)) {
		snapshot.status = LOG_FATAL_SNAPSHOT_CHANGED;
		snapshot.copied_bytes = 0;
		return snapshot;
	}
	snapshot.status = LOG_FATAL_SNAPSHOT_OK;
	snapshot.commit_sequence = generation_after / 2;
	return snapshot;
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
	uint32_t head = atomic_load(&log_head, ATOMIC_RELAXED);
	if(atomic_load(&nr_rotated, ATOMIC_RELAXED) > 0) {
		length = LOG_BUF_SIZE - head;
		memcpy(log_flush_buf, log_buf + head, length);
	}
	memcpy(log_flush_buf + length, log_buf, head);
	length += head;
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
