#include <kernel/fatal_dump.h>

#include <drv/early_serial.h>
#include <kernel/cpu.h>
#include <kernel/log.h>
#include <kernel/meta.h>
#include <kernel/paging.h>
#include <kernel/sched.h>

#define FATAL_RING_TAIL_CAPACITY 4096
#define FATAL_STACK_MAX_DEPTH 32
#define FATAL_STACK_MAX_FRAME_SPAN 4096

static char fatal_ring_tail[FATAL_RING_TAIL_CAPACITY] __attribute__((aligned(64)));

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
	early_serial_emergency_write(line, length);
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
			early_serial_emergency_write(line, output);
			output = 0;
		}
	}
	if(output != 0) {
		line[output++] = '\n';
		early_serial_emergency_write(line, output);
	}
}

void x86_fatal_dump_begin(const char *reason) {
	write_line("zero.fatal.envelope.v1 begin reason=", reason);
}

void x86_fatal_dump_section(const char *schema, const char *data, size_t length) {
	write_line(schema, " begin");
	if(data && length != 0) {
		early_serial_emergency_write(data, length);
		if(data[length - 1] != '\n')
			early_serial_emergency_write("\n", 1);
	}
	write_line(schema, " end");
}

static bool stack_contains(uintptr_t bottom, uintptr_t top, uintptr_t address,
		size_t length) {
	return bottom != 0 && top > bottom && address >= bottom
		&& address <= top && length <= top - address;
}

static bool fatal_stack_bounds(uintptr_t frame_pointer, uintptr_t stack_pointer,
		uintptr_t *bottom, uintptr_t *top) {
	thread_t *thread = per_cpu->current_thread;
	if(thread && stack_contains(thread->stack_bottom, thread->stack_top,
			stack_pointer, sizeof(uintptr_t))
			&& stack_contains(thread->stack_bottom, thread->stack_top,
				frame_pointer, 2 * sizeof(uintptr_t))) {
		*bottom = thread->stack_bottom;
		*top = thread->stack_top;
		return true;
	}
	const volatile guarded_stack_mapping_t *bootstrap = &per_cpu->bootstrap_stack;
	if(stack_contains(bootstrap->usable_bottom, bootstrap->usable_top,
			stack_pointer, sizeof(uintptr_t))
			&& stack_contains(bootstrap->usable_bottom, bootstrap->usable_top,
				frame_pointer, 2 * sizeof(uintptr_t))) {
		*bottom = bootstrap->usable_bottom;
		*top = bootstrap->usable_top;
		return true;
	}
	for(size_t index = 0; index < 3; ++index) {
		const volatile guarded_stack_mapping_t *stack = &per_cpu->ist_stack[index];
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

void x86_fatal_dump_stack(uintptr_t frame_pointer, uintptr_t stack_pointer,
		bool cpu_state_available) {
	uintptr_t bottom = 0;
	uintptr_t top = 0;
	if(!cpu_state_available || !paging_vaddr_canonical(frame_pointer)
			|| !paging_vaddr_canonical(stack_pointer)
			|| !fatal_stack_bounds(frame_pointer, stack_pointer, &bottom, &top)) {
		write_line("zero.fatal.stack.v1 begin status=", "unavailable");
		write_line("zero.fatal.stack.v1 end status=", "unavailable");
		return;
	}

	write_line("zero.fatal.stack.v1 begin status=", "ok");
	uintptr_t image_base = kmeta_get_image_base();
	const char *status = "complete";
	for(size_t depth = 0; depth < FATAL_STACK_MAX_DEPTH; ++depth) {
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
			"zero.fatal.stack.v1 frame=");
		length = append_hex(line, length, sizeof(line), depth);
		length = append_text(line, length, sizeof(line), " address=");
		length = append_hex(line, length, sizeof(line), address);
		length = append_text(line, length, sizeof(line), " image_offset=");
		length = append_hex(line, length, sizeof(line),
			address >= image_base ? address - image_base : UINT64_MAX);
		if(length < sizeof(line)) line[length++] = '\n';
		early_serial_emergency_write(line, length);
		if(next == 0) break;
		if(!paging_vaddr_canonical(next) || next <= frame_pointer) {
			status = "nonmonotonic";
			break;
		}
		if(next - frame_pointer > FATAL_STACK_MAX_FRAME_SPAN) {
			status = "span";
			break;
		}
		frame_pointer = next;
		if(depth + 1 == FATAL_STACK_MAX_DEPTH) status = "depth";
	}
	write_line("zero.fatal.stack.v1 end status=", status);
}

void x86_fatal_dump_stop(const apic_fatal_stop_result_t *result) {
	char line[320];
	size_t length = append_text(line, 0, sizeof(line), "zero.fatal.stop.v1");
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
	early_serial_emergency_write(line, length);

	if(result->delivery_failed || result->acknowledgements < result->targets) {
		static const char warning[] =
			"fatal-stop incomplete: one or more CPUs did not enter NMI stop\n";
		early_serial_emergency_write(warning, sizeof(warning) - 1);
	} else {
		static const char complete[] =
			"fatal-stop complete: all started remote CPUs acknowledged\n";
		early_serial_emergency_write(complete, sizeof(complete) - 1);
	}
}

void x86_fatal_dump_ring(void) {
	log_fatal_snapshot_t snapshot = log_fatal_snapshot_tail(fatal_ring_tail,
		sizeof(fatal_ring_tail));
	char line[384];
	size_t length = append_text(line, 0, sizeof(line),
		"zero.fatal.ring.v1 begin status=");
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
	early_serial_emergency_write(line, length);
	if(snapshot.status == LOG_FATAL_SNAPSHOT_OK && snapshot.copied_bytes != 0)
		write_hex_payload(fatal_ring_tail, snapshot.copied_bytes);
	early_serial_emergency_write("zero.fatal.ring.v1 end\n",
		sizeof("zero.fatal.ring.v1 end\n") - 1);
}

void x86_fatal_dump_end(void) {
	early_serial_emergency_write("zero.fatal.envelope.v1 end\n",
		sizeof("zero.fatal.envelope.v1 end\n") - 1);
}
