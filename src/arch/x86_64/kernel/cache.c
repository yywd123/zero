#include <kernel/cache.h>

#include <kernel/io.h>
#include <kernel/machine_conf.h>

#include <kernel/panic.h>

#ifdef ZERO_HOST_TEST
static const x86_cache_test_backend_t *test_backend;

void x86_cache_set_test_backend(const x86_cache_test_backend_t *backend) {
	test_backend = backend;
}

void x86_cache_set_test_config(const x86_cache_config_t *config) {
	g_machine_conf.cache_line_bytes = config ? config->line_size : 0;
	g_machine_conf.cache_writeback_method = config
		? config->writeback_method : X86_CACHE_WRITEBACK_NONE;
}
#endif

static bool power_of_two(uint16_t value) {
	return value && (value & (value - 1)) == 0;
}

int x86_cache_config_from_cpuid(const x86_cache_cpuid_snapshot_t *snapshot,
		x86_cache_config_t *config) {
	if(!snapshot || !config || snapshot->max_basic_leaf < 1
			|| !(snapshot->leaf1_edx & CPUID_FEATURE_CLFLUSH))
		return -ENOTSUP;
	uint16_t line_size = ((snapshot->leaf1_ebx >> 8) & 0xff) * 8;
	if(!power_of_two(line_size) || line_size > MEM_4K) return -EINVAL;
	x86_cache_writeback_method_t method = X86_CACHE_WRITEBACK_CLFLUSH;
	if(snapshot->max_basic_leaf >= 7) {
		if(snapshot->leaf7_ebx & CPUID_EXTENDED_FEATURE_CLWB)
			method = X86_CACHE_WRITEBACK_CLWB;
		else if(snapshot->leaf7_ebx & CPUID_EXTENDED_FEATURE_CLFLUSHOPT)
			method = X86_CACHE_WRITEBACK_CLFLUSHOPT;
	}
	*config = (x86_cache_config_t) {
		.line_size = line_size,
		.writeback_method = method,
	};
	return 0;
}

static void current_config(x86_cache_config_t *config) {
	x86_cache_cpuid_snapshot_t snapshot = {
		.max_basic_leaf = io_cpuid_max(CPUID_LEAF_BASIC_MAX),
	};
	uint32_t eax;
	uint32_t ecx;
	io_cpuid(CPUID_LEAF_FEATURES, &eax, &snapshot.leaf1_ebx, &ecx,
		&snapshot.leaf1_edx);
	if(snapshot.max_basic_leaf >= CPUID_LEAF_EXTENDED_FEATURES) {
		uint32_t edx;
		io_cpuid_count(CPUID_LEAF_EXTENDED_FEATURES, 0, &eax,
			&snapshot.leaf7_ebx, &ecx, &edx);
	}
	if(x86_cache_config_from_cpuid(&snapshot, config) != 0)
		*config = (x86_cache_config_t){0};
}

void x86_cache_validate_cpu(void) {
	x86_cache_config_t config;
	current_config(&config);
	if(config.line_size != g_machine_conf.cache_line_bytes
			|| config.writeback_method != g_machine_conf.cache_writeback_method)
		panic("cpu: cache writeback capability mismatch line=%u/%u method=%u/%u",
			config.line_size, g_machine_conf.cache_line_bytes,
			config.writeback_method, g_machine_conf.cache_writeback_method);
}

bool x86_cache_writeback_available(void) {
	return g_machine_conf.cache_line_bytes != 0
		&& g_machine_conf.cache_writeback_method != X86_CACHE_WRITEBACK_NONE;
}

const char *x86_cache_writeback_method_name(void) {
	switch(g_machine_conf.cache_writeback_method) {
	case X86_CACHE_WRITEBACK_CLWB: return "clwb";
	case X86_CACHE_WRITEBACK_CLFLUSHOPT: return "clflushopt";
	case X86_CACHE_WRITEBACK_CLFLUSH: return "clflush";
	default: return "none";
	}
}

static void emit_event(x86_cache_test_event_t event, uintptr_t data) {
#ifdef ZERO_HOST_TEST
	if(test_backend && test_backend->event)
		test_backend->event(event, g_machine_conf.cache_writeback_method, data);
#else
	(void)event;
	(void)data;
#endif
}

static void writeback_line(uintptr_t address) {
	emit_event(X86_CACHE_TEST_WRITEBACK_LINE, address);
#ifndef ZERO_HOST_TEST
	switch(g_machine_conf.cache_writeback_method) {
	case X86_CACHE_WRITEBACK_CLWB:
		asm volatile("clwb (%0)" : : "r"(address) : "memory");
		break;
	case X86_CACHE_WRITEBACK_CLFLUSHOPT:
		asm volatile("clflushopt (%0)" : : "r"(address) : "memory");
		break;
	case X86_CACHE_WRITEBACK_CLFLUSH:
		asm volatile("clflush (%0)" : : "r"(address) : "memory");
		break;
	default:
		break;
	}
#endif
}

int x86_cache_writeback_range(const void *address, size_t size) {
	if(size == 0) return 0;
	if(!address) return -EINVAL;
	if(!x86_cache_writeback_available()) return -ENOTSUP;
	uintptr_t start = (uintptr_t)address;
	if(size - 1 > UINTPTR_MAX - start) return -EOVERFLOW;
	uintptr_t mask = g_machine_conf.cache_line_bytes - 1;
	uintptr_t first = start & ~mask;
	uintptr_t last = (start + size - 1) & ~mask;
	emit_event(X86_CACHE_TEST_PRE_FENCE, 0);
#ifndef ZERO_HOST_TEST
	wmb();
#endif
	for(uintptr_t line = first;; line += g_machine_conf.cache_line_bytes) {
		writeback_line(line);
		if(line == last) break;
	}
#ifndef ZERO_HOST_TEST
	wmb();
#endif
	emit_event(X86_CACHE_TEST_POST_FENCE, 0);
	return 0;
}
