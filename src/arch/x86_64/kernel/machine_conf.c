#include <kernel/machine_conf.h>

#include <kernel/cache.h>
#include <kernel/cpu.h>
#include <kernel/io.h>

#include <kernel/panic.h>

machine_conf_t g_machine_conf = {0};

void x86_boot_probe_machine(void) {
	uint64_t cr4;
	uint32_t eax, ebx, ecx, edx;
	asm volatile("mov %%cr4, %0" : "=r"(cr4));
	if(cr4 & CR4_LA57)
		panic("Zero supports only four-level paging; LA57 firmware mode unsupported");
	cpu_validate_required_features();
	g_machine_conf.vmem_higher_half_mask = 0xffff800000000000;
	x86_cache_cpuid_snapshot_t cache_snapshot = {
		.max_basic_leaf = io_cpuid_max(CPUID_LEAF_BASIC_MAX),
	};
	io_cpuid(CPUID_LEAF_FEATURES, &eax, &ebx, &ecx, &edx);
	cache_snapshot.leaf1_ebx = ebx;
	cache_snapshot.leaf1_edx = edx;
	if(cache_snapshot.max_basic_leaf >= CPUID_LEAF_EXTENDED_FEATURES)
		io_cpuid_count(CPUID_LEAF_EXTENDED_FEATURES, 0, &eax,
			&cache_snapshot.leaf7_ebx, &ecx, &edx);
	x86_cache_config_t cache_config;
	if(x86_cache_config_from_cpuid(&cache_snapshot, &cache_config) == 0) {
		g_machine_conf.cache_line_bytes = cache_config.line_size;
		g_machine_conf.cache_writeback_method = cache_config.writeback_method;
	}
	io_cpuid(CPUID_LEAF_EXTENDED_MAX, &eax, &ebx, &ecx, &edx);
	uint32_t max_extended_leaf = eax;
	if(max_extended_leaf < CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES)
		panic("x86_64 extended CPUID leaves are required");
	io_cpuid(CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES,
		&eax, &ebx, &ecx, &edx);
	if(edx & CPUID_EXTENDED_PROCESSOR_FEATURE_PDPE1GB)
		g_machine_conf.config0 |= MC_0_PDPE1GB;
	uint32_t physical_address_bits = 40;
	if(max_extended_leaf >= CPUID_LEAF_ADDRESS_WIDTH) {
		io_cpuid(CPUID_LEAF_ADDRESS_WIDTH, &eax, &ebx, &ecx, &edx);
		physical_address_bits = eax & 0xff;
	}
	if(physical_address_bits < 32 || physical_address_bits > 52)
		panic("x86_64 invalid physical address width %u", physical_address_bits);
	g_machine_conf.physical_address_bits = physical_address_bits;
	io_wrmsr(MSR_EFER, io_rdmsr(MSR_EFER) | EFER_NXE);
}
