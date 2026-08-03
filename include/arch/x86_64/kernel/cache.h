#pragma once

typedef enum x86_cache_writeback_method {
	X86_CACHE_WRITEBACK_NONE,
	X86_CACHE_WRITEBACK_CLFLUSH,
	X86_CACHE_WRITEBACK_CLFLUSHOPT,
	X86_CACHE_WRITEBACK_CLWB,
} x86_cache_writeback_method_t;

typedef struct x86_cache_cpuid_snapshot {
	uint32_t max_basic_leaf;
	uint32_t leaf1_ebx;
	uint32_t leaf1_edx;
	uint32_t leaf7_ebx;
} x86_cache_cpuid_snapshot_t;

typedef struct x86_cache_config {
	uint16_t line_size;
	x86_cache_writeback_method_t writeback_method;
} x86_cache_config_t;

int x86_cache_config_from_cpuid(const x86_cache_cpuid_snapshot_t *snapshot,
	x86_cache_config_t *config);
void x86_cache_validate_cpu(void);
bool x86_cache_writeback_available(void);
const char *x86_cache_writeback_method_name(void);
int x86_cache_writeback_range(const void *address, size_t size);

typedef enum x86_cache_test_event {
	X86_CACHE_TEST_PRE_FENCE,
	X86_CACHE_TEST_WRITEBACK_LINE,
	X86_CACHE_TEST_POST_FENCE,
} x86_cache_test_event_t;

#ifdef ZERO_HOST_TEST
typedef struct x86_cache_test_backend {
	void (*event)(x86_cache_test_event_t event,
		x86_cache_writeback_method_t method, uintptr_t address);
} x86_cache_test_backend_t;

void x86_cache_set_test_backend(const x86_cache_test_backend_t *backend);
void x86_cache_set_test_config(const x86_cache_config_t *config);
#endif
