#include <kernel/root_report.h>
#include <kernel/terminal_dump.h>

#include <drv/emergency_serial.h>
#include <kernel/cpu.h>
#include <kernel/boot_nonce.h>
#include <kernel/diagnostic_record.h>
#include <kernel/fatal_capture.h>
#include <kernel/formatted_message_record.h>
#include <kernel/io.h>
#include <kernel/log.h>
#include <kernel/meta.h>
#include <kernel/paging.h>
#include <kernel/sched.h>

#define TERMINAL_RING_CAPACITY (32 * 1024)
#define TERMINAL_STACK_MAX_DEPTH 32
#define TERMINAL_STACK_MAX_FRAME_SPAN 4096
#define TERMINAL_STACK_MAX_TOTAL_SPAN (32 * 1024)
#define TERMINAL_CPU_RECORD_CAPACITY 256
#define TERMINAL_CPU_COMMITTED_WIRE_SIZE 193
#define TERMINAL_DIAGNOSTIC_RECORD_LIMIT 256
#define TERMINAL_FORMATTED_MESSAGE_RECORD_LIMIT 64

#define TERMINAL_CPU_FLAG_DIAG_READY BIT(0)
#define TERMINAL_CPU_FLAG_TARGETED BIT(1)
#define TERMINAL_CPU_FLAG_ACKNOWLEDGED BIT(2)
#define TERMINAL_CPU_FLAG_LOCAL BIT(3)

typedef struct terminal_cpu_snapshot {
	uint32_t apic_id;
	uint8_t slot_state;
	uint8_t cpu_flags;
	x86_crash_record_t record;
} terminal_cpu_snapshot_t;

static char terminal_ring[TERMINAL_RING_CAPACITY] __attribute__((aligned(64)));
static diagnostic_record_t terminal_diagnostic_records[DIAGNOSTIC_RECORD_CAPACITY]
	__attribute__((aligned(64)));
static formatted_message_record_t
	terminal_formatted_message_records[TERMINAL_FORMATTED_MESSAGE_RECORD_LIMIT]
	__attribute__((aligned(64)));
static terminal_cpu_snapshot_t
	terminal_cpu_snapshots[TERMINAL_CPU_RECORD_CAPACITY]
	__attribute__((aligned(64)));
static uint8_t terminal_cpu_payload[
	TERMINAL_CPU_RECORD_CAPACITY * TERMINAL_CPU_COMMITTED_WIRE_SIZE]
	__attribute__((aligned(64)));
static uint32_t terminal_frames_remaining;
static uint32_t terminal_records_remaining;

typedef struct terminal_dump_descriptor {
	const char *kind;
	const char *reason;
	const char *trigger;
	const char *entry;
	const char *origin;
} terminal_dump_descriptor_t;

static terminal_dump_descriptor_t terminal_dump_descriptor(
		x86_terminal_dump_kind_t kind) {
	switch(kind) {
		case X86_TERMINAL_DUMP_ROOT_MAIN_EXIT:
			return (terminal_dump_descriptor_t) {
				.kind = "termination", .reason = "root-main-thread-exit",
				.trigger = "guest",
			};
#ifdef QEMU_INTEGRATION_TEST
		case X86_TERMINAL_DUMP_COMPLETION_TEST_PASS:
			return (terminal_dump_descriptor_t) {
				.kind = "completion", .reason = "test-pass", .trigger = "guest",
			};
		case X86_TERMINAL_DUMP_COMPLETION_TEST_FAIL:
			return (terminal_dump_descriptor_t) {
				.kind = "completion", .reason = "test-fail", .trigger = "guest",
			};
#endif

		case X86_TERMINAL_DUMP_FATAL_PANIC:
			return (terminal_dump_descriptor_t) {
				.kind = "fatal", .reason = "panic", .trigger = "guest",
			};
		case X86_TERMINAL_DUMP_FATAL_KERNEL_EXCEPTION:
			return (terminal_dump_descriptor_t) {
				.kind = "fatal", .reason = "kernel-exception",
				.trigger = "guest",
			};
		case X86_TERMINAL_DUMP_FATAL_IST:
			return (terminal_dump_descriptor_t) {
				.kind = "fatal", .reason = "ist", .trigger = "guest",
			};
		case X86_TERMINAL_DUMP_DIAGNOSTIC_NMI_SNAPSHOT:
			return (terminal_dump_descriptor_t) {
				.kind = "diagnostic", .reason = "nmi-snapshot",
				.entry = "architectural-nmi", .origin = "unknown",
			};
	}
	__builtin_unreachable();
}

static const char *boot_nonce_source_name(x86_boot_nonce_source_t source) {
	if(source == X86_BOOT_NONCE_SOURCE_RDSEED) return "rdseed";
	if(source == X86_BOOT_NONCE_SOURCE_RDRAND) return "rdrand";
	return "none";
}

static size_t append_text(char *buffer, size_t offset, size_t capacity,
		const char *text) {
	while(*text && offset < capacity) buffer[offset++] = *text++;
	return offset;
}

static size_t append_hex(char *buffer, size_t offset, size_t capacity,
		uint64_t value) {
	static const char digits[] = "0123456789abcdef";
	for(int shift = 60; shift >= 0 && offset < capacity; shift -= 4)
		buffer[offset++] = digits[(value >> shift) & 0xf];
	return offset;
}

static void write_line(const char *prefix, const char *value) {
	char line[192];
	size_t length = append_text(line, 0, sizeof(line), prefix);
	length = append_text(line, length, sizeof(line), value);
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);
}

static void dump_boot_nonce(void) {
	char line[192];
	x86_boot_nonce_t nonce;
	x86_boot_nonce_snapshot(&nonce);
	size_t length = append_text(line, 0, sizeof(line),
		"zero.dump.boot.v1 status=");
	length = append_text(line, length, sizeof(line),
		nonce.status == X86_BOOT_NONCE_AVAILABLE ? "available" : "unavailable");
	length = append_text(line, length, sizeof(line), " source=");
	length = append_text(line, length, sizeof(line),
		boot_nonce_source_name(nonce.source));
	length = append_text(line, length, sizeof(line), " nonce=");
	if(nonce.status == X86_BOOT_NONCE_AVAILABLE) {
		length = append_hex(line, length, sizeof(line), nonce.words[0]);
		length = append_hex(line, length, sizeof(line), nonce.words[1]);
	} else {
		length = append_text(line, length, sizeof(line), "unavailable");
	}
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);
}

static void write_hex_payload(const char *data, size_t length) {
	static const char digits[] = "0123456789abcdef";
	char line[129];
	size_t output = 0;
	for(size_t index = 0; index < length; ++index) {
		uint8_t value = (uint8_t)data[index];
		line[output++] = digits[value >> 4];
		line[output++] = digits[value & 0xf];
		if(output == sizeof(line) - 1) {
			line[output++] = '\n';
			emergency_serial_write(line, output);
			output = 0;
		}
	}
	if(output != 0) {
		line[output++] = '\n';
		emergency_serial_write(line, output);
	}
}

void x86_terminal_dump_begin(x86_terminal_dump_kind_t kind) {
	terminal_frames_remaining = TERMINAL_STACK_MAX_DEPTH;
	terminal_records_remaining = TERMINAL_DIAGNOSTIC_RECORD_LIMIT;
	terminal_dump_descriptor_t descriptor = terminal_dump_descriptor(kind);
	char line[384];
	const uint8_t *build_id = NULL;
	size_t build_id_size = 0;
	size_t length = append_text(line, 0, sizeof(line),
		"zero.dump.envelope.v1 begin kind=");
	length = append_text(line, length, sizeof(line), descriptor.kind);
	length = append_text(line, length, sizeof(line), " reason=");
	length = append_text(line, length, sizeof(line), descriptor.reason);
	if(descriptor.trigger) {
		length = append_text(line, length, sizeof(line), " trigger=");
		length = append_text(line, length, sizeof(line), descriptor.trigger);
	}
	if(descriptor.entry) {
		length = append_text(line, length, sizeof(line), " entry=");
		length = append_text(line, length, sizeof(line), descriptor.entry);
	}
	if(descriptor.origin) {
		length = append_text(line, length, sizeof(line), " origin=");
		length = append_text(line, length, sizeof(line), descriptor.origin);
	}
	if(kind != X86_TERMINAL_DUMP_ROOT_MAIN_EXIT) {
		length = append_text(line, length, sizeof(line), " version_id=");
		length = append_text(line, length, sizeof(line), kmeta_get_version_id());
		length = append_text(line, length, sizeof(line), " build_triple=");
		length = append_text(line, length, sizeof(line), kmeta_get_build_triple());
		length = append_text(line, length, sizeof(line), " image_base=");
		length = append_hex(line, length, sizeof(line), kmeta_get_image_base());
	}
	length = append_text(line, length, sizeof(line), " build_id=");
	if(kmeta_get_gnu_build_id(&build_id, &build_id_size)
			&& build_id_size > 0 && build_id_size <= 64) {
		static const char digits[] = "0123456789abcdef";
		for(size_t index = 0; index < build_id_size && length + 2 <= sizeof(line); ++index) {
			line[length++] = digits[build_id[index] >> 4];
			line[length++] = digits[build_id[index] & 0xf];
		}
	} else {
		length = append_text(line, length, sizeof(line), "unknown");
	}
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);
	dump_boot_nonce();
}

void x86_terminal_dump_section(const char *schema, const char *data,
		size_t length) {
	write_line(schema, " begin");
	if(data && length != 0) {
		emergency_serial_write(data, length);
		if(data[length - 1] != '\n')
			emergency_serial_write("\n", 1);
	}
	write_line(schema, " end");
}

/*
 * stop_status 的三个取值按证据强度分档：
 *   unknown    — 连“启动了哪些 CPU”都没有确定答案，谈停止覆盖没有意义
 *   incomplete — 覆盖已知，但 availability/delivery/ACK 明说有缺口
 *   complete   — 覆盖已知，且每个目标 CPU 都确认了
 */
const char *x86_terminal_stop_status(bool coverage_known,
		const apic_fatal_stop_result_t *stop) {
	if(!coverage_known || !stop) return "unknown";
	if(!stop->stop_available || stop->delivery_failed
			|| stop->acknowledgements < stop->targets) return "incomplete";
	return "complete";
}

/*
 * 终态报告按需重发：状态已冻结，重发只是同一份事实的第 N 次投递，
 * 所以除 delivery 计数外必须逐字节相同——这本身就是"真的停住了"的自证。
 * 不能用 hlt 等下一次触发：cli 之后没有可依赖的中断源，而开 timer 会把时钟
 * 和普通工作重新请回来，与终态语义冲突。
 */
static void root_main_dump_emit(const root_terminal_facts_t *facts,
		const apic_fatal_stop_result_t *stop, uint32_t report_delivery) {
	emergency_serial_terminal_seize();
	x86_terminal_dump_begin(X86_TERMINAL_DUMP_ROOT_MAIN_EXIT);
	static const char *const sources[] = {
		"unknown", "thread-exit", "process-exit", "process-terminate",
		"thread-terminate", "user-fault", "process-dying", "address-space-unavailable",
	};
	static const char *const reasons[] = {
		"unknown", "normal", "terminated", "user-fault", "last-thread", "construction",
	};
	char line[768];
	size_t n = append_text(line, 0, sizeof(line), "main_state=exited main_source=");
	n = append_text(line, n, sizeof(line), sources[facts->main.source]);
	n = append_text(line, n, sizeof(line), " main_status_state=");
	bool na = facts->main.source == ROOT_MAIN_THREAD_EXIT
		|| facts->main.source == ROOT_MAIN_THREAD_TERMINATE;
	n = append_text(line, n, sizeof(line), na ? "not-applicable"
		: facts->main.status_known ? "known" : "unknown");
	if(!na && facts->main.status_known) {
		n = append_text(line, n, sizeof(line), " main_status=");
		n = append_hex(line, n, sizeof(line), (uint64_t)facts->main.status);
	}
	n = append_text(line, n, sizeof(line), " primary_state=");
	n = append_text(line, n, sizeof(line), facts->primary_present ? "present" : "absent");
	if(facts->primary_present) {
		n = append_text(line, n, sizeof(line), " primary_reason=");
		n = append_text(line, n, sizeof(line), reasons[facts->primary_reason]);
		n = append_text(line, n, sizeof(line), " primary_status_state=");
		n = append_text(line, n, sizeof(line), facts->primary_status_known ? "known" : "unknown");
		if(facts->primary_status_known) {
			n = append_text(line, n, sizeof(line), " primary_status=");
			n = append_hex(line, n, sizeof(line), (uint64_t)facts->primary_status);
		}
	}
	n = append_text(line, n, sizeof(line), " stop_available=");
	n = append_hex(line, n, sizeof(line), stop->stop_available);
	n = append_text(line, n, sizeof(line), " delivery_failed=");
	n = append_hex(line, n, sizeof(line), stop->delivery_failed);
	n = append_text(line, n, sizeof(line), " targets=");
	n = append_hex(line, n, sizeof(line), stop->targets);
	n = append_text(line, n, sizeof(line), " acknowledgements=");
	n = append_hex(line, n, sizeof(line), stop->acknowledgements);
	cpu_start_coverage_t coverage = cpu_start_coverage_snapshot();
	bool coverage_known = cpu_start_coverage_known(&coverage);
	n = append_text(line, n, sizeof(line), " started_cpu_coverage=");
	n = append_text(line, n, sizeof(line), coverage_known ? "proven" : "unknown");
	n = append_text(line, n, sizeof(line), " started=");
	n = append_hex(line, n, sizeof(line), coverage.started);
	n = append_text(line, n, sizeof(line), " skipped_unusable=");
	n = append_hex(line, n, sizeof(line), coverage.skipped_unusable);
	n = append_text(line, n, sizeof(line), " stop_status=");
	n = append_text(line, n, sizeof(line),
			x86_terminal_stop_status(coverage_known, stop));
	n = append_text(line, n, sizeof(line), " report_delivery=");
	n = append_hex(line, n, sizeof(line), report_delivery);
	line[n++] = '\n';
	x86_terminal_dump_section("zero.dump.root-terminal.experimental", line, n);
	/*
	 * root 自述：Kernel 只搬运字节，不解析、不格式化。size 非零即视为已提交；
	 * 读取发生在 root main thread 终止之后的这条路径上，只读一次。
	 */
	size_t report_size = root_report_size();
	if(report_size != 0) {
		write_line("zero.dump.root-report.experimental", " begin");
		char chunk[256];
		for(size_t offset = 0; offset < report_size;) {
			size_t take = sizeof(chunk);
			if(take > report_size - offset) take = report_size - offset;
			size_t got = root_report_read(offset, chunk, take);
			if(got == 0) break;
			emergency_serial_write(chunk, got);
			offset += got;
		}
		/* 分隔换行属于 framing，不改变 root 写的字节内容。 */
		emergency_serial_write("\n", 1);
		write_line("zero.dump.root-report.experimental", " end");
	}
	x86_terminal_dump_end();
}

typedef struct terminal_idtr {
	uint16_t limit;
	uint64_t base;
} __attribute__((packed)) terminal_idtr_t;

[[noreturn]] static void terminal_platform_reboot(void) {
	static const char resetting[] = "resetting...\n";
	emergency_serial_write(resetting, sizeof(resetting) - 1);
	emergency_serial_flush();
	/* 先走 8042 reset，再走 chipset reset control，最后用 triple fault 兜底。 */
	for(uint32_t spin = 0; spin < 100000; spin++) {
		if((io_read8(0x64) & 0x02) == 0) break;
		asm volatile("pause");
	}
	io_write8(0x64, 0xfe);
	io_write8(0xcf9, 0x02);
	io_write8(0xcf9, 0x06);
	terminal_idtr_t idtr = { .limit = 0, .base = 0 };
	asm volatile("cli\n	lidt %0\n	int3" : : "m"(idtr) : "memory");
	for(;;) asm volatile("hlt");
}

x86_terminal_serial_event_t x86_terminal_serial_wait_event(void) {
	uint8_t byte = 0;
	while(!emergency_serial_try_read(&byte))
		asm volatile("pause");
	if(byte != 0x1b)
		return X86_TERMINAL_SERIAL_EVENT_REDUMP;
	while(!emergency_serial_try_read(&byte))
		asm volatile("pause");
	if(byte == 'r' || byte == 'R')
		return X86_TERMINAL_SERIAL_EVENT_REBOOT;
	return X86_TERMINAL_SERIAL_EVENT_REDUMP;
}

[[noreturn]] void x86_terminal_wait_reboot(void) {
	for(;;) {
		if(x86_terminal_serial_wait_event() == X86_TERMINAL_SERIAL_EVENT_REBOOT)
			terminal_platform_reboot();
	}
}

[[noreturn]] void x86_terminal_root_main_exit(const root_terminal_facts_t *facts) {
	asm volatile("cli" : : : "memory");
	apic_fatal_stop_result_t stop = apic_fatal_stop_others();
	if(stop.owner) {
		for(uint32_t report_delivery = 1;; report_delivery++) {
			root_main_dump_emit(facts, &stop, report_delivery);
			if(emergency_serial_status() != EMERGENCY_SERIAL_READY) break;
			if(x86_terminal_serial_wait_event() == X86_TERMINAL_SERIAL_EVENT_REBOOT)
				terminal_platform_reboot();
		}
		x86_terminal_wait_reboot();
	}
	for(;;) asm volatile("hlt");
}

static bool stack_contains(uintptr_t bottom, uintptr_t top, uintptr_t address,
		size_t length) {
	return bottom != 0 && top > bottom && address >= bottom
		&& address <= top && length <= top - address;
}

static bool terminal_stack_bounds(const cpu_t *cpu, uintptr_t frame_pointer,
		uintptr_t stack_pointer, uintptr_t *bottom, uintptr_t *top) {
	thread_t *thread = cpu->current_thread;
	if(thread && stack_contains(thread->stack_bottom, thread->stack_top,
			stack_pointer, sizeof(uintptr_t))
			&& stack_contains(thread->stack_bottom, thread->stack_top,
				frame_pointer, 2 * sizeof(uintptr_t))) {
		*bottom = thread->stack_bottom;
		*top = thread->stack_top;
		return true;
	}
	const volatile guarded_stack_mapping_t *bootstrap = &cpu->bootstrap_stack;
	if(stack_contains(bootstrap->usable_bottom, bootstrap->usable_top,
			stack_pointer, sizeof(uintptr_t))
			&& stack_contains(bootstrap->usable_bottom, bootstrap->usable_top,
				frame_pointer, 2 * sizeof(uintptr_t))) {
		*bottom = bootstrap->usable_bottom;
		*top = bootstrap->usable_top;
		return true;
	}
	for(size_t index = 0; index < 3; ++index) {
		const volatile guarded_stack_mapping_t *stack = &cpu->ist_stack[index];
		if(stack_contains(stack->usable_bottom, stack->usable_top,
				stack_pointer, sizeof(uintptr_t))
				&& stack_contains(stack->usable_bottom, stack->usable_top,
					frame_pointer, 2 * sizeof(uintptr_t))) {
			*bottom = stack->usable_bottom;
			*top = stack->usable_top;
			return true;
		}
	}
	return false;
}

void x86_terminal_dump_stack(uintptr_t frame_pointer, uintptr_t stack_pointer,
		bool cpu_state_available) {
	uintptr_t bottom = 0;
	uintptr_t top = 0;
	cpu_t *cpu = cpu_state_available ? cpu_diagnostic_self() : NULL;
	if(!cpu_state_available || !paging_vaddr_canonical(frame_pointer)
			|| !paging_vaddr_canonical(stack_pointer)
			|| !cpu || !terminal_stack_bounds(cpu, frame_pointer, stack_pointer,
				&bottom, &top)) {
		write_line("zero.dump.stack.v1 begin status=", "unavailable");
		write_line("zero.dump.stack.v1 end status=", "unavailable");
		return;
	}

	write_line("zero.dump.stack.v1 begin status=", "ok");
	uintptr_t image_base = kmeta_get_image_base();
	const char *status = "complete";
	uintptr_t initial_frame_pointer = frame_pointer;
	for(size_t depth = 0; depth < TERMINAL_STACK_MAX_DEPTH; ++depth) {
		if(terminal_frames_remaining == 0) {
			status = "budget";
			break;
		}
		if((frame_pointer & (sizeof(uintptr_t) - 1)) != 0
				|| !stack_contains(bottom, top, frame_pointer,
					2 * sizeof(uintptr_t))) {
			status = "bounds";
			break;
		}
		const uintptr_t *frame = (const uintptr_t *)frame_pointer;
		uintptr_t next = frame[0];
		uintptr_t address = frame[1];
		char line[256];
		size_t length = append_text(line, 0, sizeof(line),
			"zero.dump.stack.v1 frame=");
		length = append_hex(line, length, sizeof(line), depth);
		length = append_text(line, length, sizeof(line), " address=");
		length = append_hex(line, length, sizeof(line), address);
		length = append_text(line, length, sizeof(line), " image_offset=");
		length = append_hex(line, length, sizeof(line),
			address >= image_base ? address - image_base : UINT64_MAX);
		if(length < sizeof(line)) line[length++] = '\n';
		emergency_serial_write(line, length);
		terminal_frames_remaining--;
		if(next == 0) break;
		if(!paging_vaddr_canonical(next) || next <= frame_pointer) {
			status = "nonmonotonic";
			break;
		}
		if(next - frame_pointer > TERMINAL_STACK_MAX_FRAME_SPAN) {
			status = "span";
			break;
		}
		if(next - initial_frame_pointer > TERMINAL_STACK_MAX_TOTAL_SPAN) {
			status = "total-span";
			break;
		}
		frame_pointer = next;
		if(depth + 1 == TERMINAL_STACK_MAX_DEPTH) status = "depth";
	}
	write_line("zero.dump.stack.v1 end status=", status);
}

void x86_terminal_dump_stop(const apic_fatal_stop_result_t *result) {
	char line[320];
	size_t length = append_text(line, 0, sizeof(line), "zero.dump.stop.v1");
	length = append_text(line, length, sizeof(line), " targets=");
	length = append_hex(line, length, sizeof(line), result->targets);
	length = append_text(line, length, sizeof(line), " acknowledgements=");
	length = append_hex(line, length, sizeof(line), result->acknowledgements);
	length = append_text(line, length, sizeof(line), " stop_available=");
	length = append_hex(line, length, sizeof(line), result->stop_available);
	length = append_text(line, length, sizeof(line), " delivery_failed=");
	length = append_hex(line, length, sizeof(line), result->delivery_failed);
	length = append_text(line, length, sizeof(line), " status=");
	length = append_text(line, length, sizeof(line),
		result->delivery_failed || result->acknowledgements < result->targets
			? "incomplete" : "complete");
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);

	if(result->delivery_failed || result->acknowledgements < result->targets) {
		static const char warning[] =
			"terminal-stop incomplete: one or more CPUs did not enter NMI stop\n";
		emergency_serial_write(warning, sizeof(warning) - 1);
	} else {
		static const char complete[] =
			"terminal-stop complete: all started remote CPUs acknowledged\n";
		emergency_serial_write(complete, sizeof(complete) - 1);
	}
}

static void dump_ring(char *buffer, size_t capacity) {
	log_fatal_snapshot_t snapshot = log_fatal_snapshot_tail(buffer, capacity);
	char line[384];
	size_t length = append_text(line, 0, sizeof(line),
		"zero.dump.ring.v1 begin status=");
	const char *status = "changed";
	if(snapshot.status == LOG_FATAL_SNAPSHOT_OK) status = "ok";
	else if(snapshot.status == LOG_FATAL_SNAPSHOT_WRITER_ACTIVE)
		status = "writer-active";
	length = append_text(line, length, sizeof(line), status);
	length = append_text(line, length, sizeof(line), " encoding=hex");
	length = append_text(line, length, sizeof(line), " commit_sequence=");
	length = append_hex(line, length, sizeof(line), snapshot.commit_sequence);
	length = append_text(line, length, sizeof(line), " total_bytes=");
	length = append_hex(line, length, sizeof(line), snapshot.total_bytes);
	length = append_text(line, length, sizeof(line), " rotations=");
	length = append_hex(line, length, sizeof(line), snapshot.rotations);
	length = append_text(line, length, sizeof(line), " available_bytes=");
	length = append_hex(line, length, sizeof(line), snapshot.available_bytes);
	length = append_text(line, length, sizeof(line), " copied_bytes=");
	length = append_hex(line, length, sizeof(line), snapshot.copied_bytes);
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);
	if(snapshot.status == LOG_FATAL_SNAPSHOT_OK && snapshot.copied_bytes != 0)
		write_hex_payload(buffer, snapshot.copied_bytes);
	emergency_serial_write("zero.dump.ring.v1 end\n",
		sizeof("zero.dump.ring.v1 end\n") - 1);
}

static void dump_diagnostic_records(void) {
	size_t capacity = terminal_records_remaining;
	if(capacity > DIAGNOSTIC_RECORD_CAPACITY)
		capacity = DIAGNOSTIC_RECORD_CAPACITY;
	diagnostic_record_snapshot_t snapshot = diagnostic_record_snapshot(
		terminal_diagnostic_records, capacity);
	terminal_records_remaining -= snapshot.copied_records;
	char line[512];
	size_t length = append_text(line, 0, sizeof(line),
		"zero.dump.sidecar.v1 begin status=ok first_sequence=");
	length = append_hex(line, length, sizeof(line), snapshot.first_sequence);
	length = append_text(line, length, sizeof(line), " next_sequence=");
	length = append_hex(line, length, sizeof(line), snapshot.next_sequence);
	length = append_text(line, length, sizeof(line), " copied_records=");
	length = append_hex(line, length, sizeof(line), snapshot.copied_records);
	length = append_text(line, length, sizeof(line), " missing_records=");
	length = append_hex(line, length, sizeof(line), snapshot.missing_records);
	length = append_text(line, length, sizeof(line), " dropped_records=");
	length = append_hex(line, length, sizeof(line), snapshot.dropped_records);
	length = append_text(line, length, sizeof(line), " truncated=");
	length = append_hex(line, length, sizeof(line), snapshot.truncated);
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);
	for(size_t i = 0; i < snapshot.copied_records; ++i) {
		const diagnostic_record_t *record = &terminal_diagnostic_records[i];
		length = append_text(line, 0, sizeof(line),
			"zero.dump.sidecar.v1 sequence=");
		length = append_hex(line, length, sizeof(line), record->sequence);
		length = append_text(line, length, sizeof(line), " event=");
		length = append_hex(line, length, sizeof(line), record->event);
		length = append_text(line, length, sizeof(line), " status=");
		length = append_hex(line, length, sizeof(line), (uint32_t)record->status);
		length = append_text(line, length, sizeof(line), " flags=");
		length = append_hex(line, length, sizeof(line), record->flags);
		for(size_t argument = 0; argument < 4; ++argument) {
			length = append_text(line, length, sizeof(line), argument == 0
				? " arg0=" : argument == 1 ? " arg1="
				: argument == 2 ? " arg2=" : " arg3=");
			length = append_hex(line, length, sizeof(line),
				record->arguments[argument]);
		}
		length = append_text(line, length, sizeof(line), " integrity=");
		length = append_hex(line, length, sizeof(line), record->integrity);
		if(length < sizeof(line)) line[length++] = '\n';
		emergency_serial_write(line, length);
	}
	emergency_serial_write("zero.dump.sidecar.v1 end\n",
		sizeof("zero.dump.sidecar.v1 end\n") - 1);
}

static void dump_formatted_message_records(void) {
	size_t capacity = terminal_records_remaining;
	if(capacity > TERMINAL_FORMATTED_MESSAGE_RECORD_LIMIT)
		capacity = TERMINAL_FORMATTED_MESSAGE_RECORD_LIMIT;
	formatted_message_record_snapshot_t snapshot =
		formatted_message_record_snapshot(terminal_formatted_message_records,
			capacity);
	terminal_records_remaining -= snapshot.copied_records;
	char line[512];
	size_t length = append_text(line, 0, sizeof(line),
		"zero.dump.messages.v1 begin status=ok capacity=");
	length = append_hex(line, length, sizeof(line),
		FORMATTED_MESSAGE_RECORD_CAPACITY);
	length = append_text(line, length, sizeof(line),
		" first_available_sequence=");
	length = append_hex(line, length, sizeof(line),
		snapshot.first_available_sequence);
	length = append_text(line, length, sizeof(line), " first_sequence=");
	length = append_hex(line, length, sizeof(line), snapshot.first_sequence);
	length = append_text(line, length, sizeof(line), " next_sequence=");
	length = append_hex(line, length, sizeof(line), snapshot.next_sequence);
	length = append_text(line, length, sizeof(line), " copied_records=");
	length = append_hex(line, length, sizeof(line), snapshot.copied_records);
	length = append_text(line, length, sizeof(line), " missing_records=");
	length = append_hex(line, length, sizeof(line), snapshot.missing_records);
	length = append_text(line, length, sizeof(line), " dropped_records=");
	length = append_hex(line, length, sizeof(line), snapshot.dropped_records);
	length = append_text(line, length, sizeof(line), " overwritten_records=");
	length = append_hex(line, length, sizeof(line), snapshot.overwritten_records);
	length = append_text(line, length, sizeof(line), " truncated=");
	length = append_hex(line, length, sizeof(line), snapshot.truncated);
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);
	for(size_t i = 0; i < snapshot.copied_records; ++i) {
		const formatted_message_record_t *record =
			&terminal_formatted_message_records[i];
		length = append_text(line, 0, sizeof(line),
			"zero.dump.messages.v1 sequence=");
		length = append_hex(line, length, sizeof(line), record->sequence);
		length = append_text(line, length, sizeof(line), " message=");
		length = append_hex(line, length, sizeof(line), record->message);
		length = append_text(line, length, sizeof(line), " source=");
		length = append_hex(line, length, sizeof(line), record->source);
		length = append_text(line, length, sizeof(line), " flags=");
		length = append_hex(line, length, sizeof(line), record->flags);
		for(size_t argument = 0; argument < 4; ++argument) {
			length = append_text(line, length, sizeof(line), argument == 0
				? " arg0=" : argument == 1 ? " arg1="
				: argument == 2 ? " arg2=" : " arg3=");
			length = append_hex(line, length, sizeof(line),
				record->arguments[argument]);
		}
		length = append_text(line, length, sizeof(line), " integrity=");
		length = append_hex(line, length, sizeof(line), record->integrity);
		if(length < sizeof(line)) line[length++] = '\n';
		emergency_serial_write(line, length);
	}
	emergency_serial_write("zero.dump.messages.v1 end\n",
		sizeof("zero.dump.messages.v1 end\n") - 1);
}

static void sort_cpu_snapshots(size_t count) {
	for(size_t index = 1; index < count; ++index) {
		terminal_cpu_snapshot_t value = terminal_cpu_snapshots[index];
		size_t position = index;
		while(position != 0
				&& terminal_cpu_snapshots[position - 1].apic_id > value.apic_id) {
			terminal_cpu_snapshots[position] = terminal_cpu_snapshots[position - 1];
			position--;
		}
		terminal_cpu_snapshots[position] = value;
	}
}

static size_t append_u8(uint8_t *buffer, size_t offset, size_t capacity,
		uint8_t value) {
	if(offset < capacity) buffer[offset++] = value;
	return offset;
}

static size_t append_u32le(uint8_t *buffer, size_t offset, size_t capacity,
		uint32_t value) {
	for(unsigned shift = 0; shift < 32; shift += 8)
		offset = append_u8(buffer, offset, capacity, value >> shift);
	return offset;
}

static size_t append_u64le(uint8_t *buffer, size_t offset, size_t capacity,
		uint64_t value) {
	for(unsigned shift = 0; shift < 64; shift += 8)
		offset = append_u8(buffer, offset, capacity, value >> shift);
	return offset;
}

static size_t append_cpu_record(uint8_t *buffer, size_t offset, size_t capacity,
		const terminal_cpu_snapshot_t *snapshot) {
	offset = append_u32le(buffer, offset, capacity, snapshot->apic_id);
	offset = append_u8(buffer, offset, capacity, snapshot->slot_state);
	offset = append_u8(buffer, offset, capacity, snapshot->cpu_flags);
	if(snapshot->slot_state != X86_CRASH_SLOT_COMMITTED) return offset;
	const x86_crash_record_t *record = &snapshot->record;
	offset = append_u8(buffer, offset, capacity, record->source);
	offset = append_u8(buffer, offset, capacity, record->flags);
	offset = append_u8(buffer, offset, capacity, record->vector);
	offset = append_u64le(buffer, offset, capacity, record->error_code);
	const uint64_t *gprs = (const uint64_t *)&record->regs;
	for(size_t index = 0; index < sizeof(record->regs) / sizeof(uint64_t); ++index)
		offset = append_u64le(buffer, offset, capacity, gprs[index]);
	for(size_t index = 0; index < 7; ++index) {
		const uint64_t values[] = {
			record->rip, record->cs, record->rflags, record->rsp,
			record->ss, record->cr2, record->cr3,
		};
		offset = append_u64le(buffer, offset, capacity, values[index]);
	}
	return offset;
}

static void dump_crash_capture(void) {
	uint64_t ready_cpus = 0;
	uint64_t committed_cpus = 0;
	uint64_t targeted_cpus = 0;
	uint64_t targeted_committed = 0;
	uint64_t total_cpus = 0;
	size_t serialized_cpus = 0;
	cpu_t *cpu = NULL;
	cpu_t *self = cpu_diagnostic_self();
	x86_crash_record_t local = {0};
	bool local_committed = false;
	list_for_each_entry(cpu, &cpu_list, node) {
		total_cpus++;
		x86_crash_record_t record = {0};
		x86_crash_slot_state_t slot_state = x86_crash_slot_snapshot_state(
			&cpu->crash_slot, &record);
		uint64_t flags = atomic_load(&cpu->flags, ATOMIC_ACQUIRE);
		bool targeted = atomic_load(&cpu->fatal_stop_targeted, ATOMIC_ACQUIRE);
		bool acknowledged = atomic_load(&cpu->fatal_stop_acknowledged,
			ATOMIC_ACQUIRE);
		if(flags & CPU_DIAG_READY)
			ready_cpus++;
		bool committed = slot_state == X86_CRASH_SLOT_COMMITTED;
		if(committed) committed_cpus++;
		if(targeted) {
			targeted_cpus++;
			if(committed) targeted_committed++;
		}
		if(cpu == self && committed) {
			local = record;
			local_committed = true;
		}
		if(serialized_cpus < TERMINAL_CPU_RECORD_CAPACITY) {
			terminal_cpu_snapshot_t *snapshot =
				&terminal_cpu_snapshots[serialized_cpus++];
			*snapshot = (terminal_cpu_snapshot_t) {
				.apic_id = cpu->apic_id,
				.slot_state = slot_state,
				.cpu_flags = ((flags & CPU_DIAG_READY)
					? TERMINAL_CPU_FLAG_DIAG_READY : 0)
					| (targeted ? TERMINAL_CPU_FLAG_TARGETED : 0)
					| (acknowledged ? TERMINAL_CPU_FLAG_ACKNOWLEDGED : 0)
					| (cpu == self ? TERMINAL_CPU_FLAG_LOCAL : 0),
				.record = record,
			};
		}
	}
	sort_cpu_snapshots(serialized_cpus);
	bool complete = local_committed && targeted_cpus == targeted_committed;
	char line[512];
	size_t length = append_text(line, 0, sizeof(line),
		"zero.dump.capture.v1 status=");
	length = append_text(line, length, sizeof(line),
		complete ? "complete" : "incomplete");
	length = append_text(line, length, sizeof(line), " ready_cpus=");
	length = append_hex(line, length, sizeof(line), ready_cpus);
	length = append_text(line, length, sizeof(line), " committed_cpus=");
	length = append_hex(line, length, sizeof(line), committed_cpus);
	length = append_text(line, length, sizeof(line), " targeted_cpus=");
	length = append_hex(line, length, sizeof(line), targeted_cpus);
	length = append_text(line, length, sizeof(line), " targeted_committed=");
	length = append_hex(line, length, sizeof(line), targeted_committed);
	length = append_text(line, length, sizeof(line), " local_status=");
	length = append_text(line, length, sizeof(line),
		local_committed ? "committed" : "missing");
	length = append_text(line, length, sizeof(line), " local_source=");
	length = append_hex(line, length, sizeof(line), local.source);
	length = append_text(line, length, sizeof(line), " local_vector=");
	length = append_hex(line, length, sizeof(line), local.vector);
	length = append_text(line, length, sizeof(line), " local_rip=");
	length = append_hex(line, length, sizeof(line), local.rip);
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);

	size_t payload_bytes = 0;
	for(size_t index = 0; index < serialized_cpus; ++index)
		payload_bytes = append_cpu_record(terminal_cpu_payload, payload_bytes,
			sizeof(terminal_cpu_payload), &terminal_cpu_snapshots[index]);
	length = append_text(line, 0, sizeof(line),
		"zero.dump.cpus.v1 begin status=");
	length = append_text(line, length, sizeof(line),
		total_cpus == serialized_cpus ? "complete" : "truncated");
	length = append_text(line, length, sizeof(line), " encoding=hex total_cpus=");
	length = append_hex(line, length, sizeof(line), total_cpus);
	length = append_text(line, length, sizeof(line), " serialized_cpus=");
	length = append_hex(line, length, sizeof(line), serialized_cpus);
	length = append_text(line, length, sizeof(line), " payload_bytes=");
	length = append_hex(line, length, sizeof(line), payload_bytes);
	if(length < sizeof(line)) line[length++] = '\n';
	emergency_serial_write(line, length);
	write_hex_payload((const char *)terminal_cpu_payload, payload_bytes);
	emergency_serial_write("zero.dump.cpus.v1 end\n",
		sizeof("zero.dump.cpus.v1 end\n") - 1);
}

void x86_terminal_dump_capture(void) {
	dump_crash_capture();
}

void x86_terminal_dump_ring(void) {
	dump_formatted_message_records();
	dump_diagnostic_records();
	dump_ring(terminal_ring, sizeof(terminal_ring));
}

void x86_terminal_dump_end(void) {
	emergency_serial_write("zero.dump.envelope.v1 end\n",
		sizeof("zero.dump.envelope.v1 end\n") - 1);
}
