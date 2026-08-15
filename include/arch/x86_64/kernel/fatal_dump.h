#pragma once

#include <kernel/apic.h>

void x86_fatal_dump_begin(const char *reason);
void x86_fatal_dump_begin_diagnostic(void);
void x86_fatal_dump_section(const char *schema, const char *data, size_t length);
void x86_fatal_dump_stack(uintptr_t frame_pointer, uintptr_t stack_pointer,
	bool cpu_state_available);
void x86_fatal_dump_stop(const apic_fatal_stop_result_t *result);
void x86_fatal_dump_capture(void);
void x86_fatal_dump_ring(void);
void x86_fatal_dump_end(void);
