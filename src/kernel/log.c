#include <kernel/log.h>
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
	irq_spinlock_release(&log_output_lock, output_flags);

	return n;
}
