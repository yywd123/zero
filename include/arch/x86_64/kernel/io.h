#pragma once

#define CPUID_LEAF_BASIC_MAX 0x00000000U
#define CPUID_LEAF_FEATURES 0x00000001U
#define CPUID_LEAF_EXTENDED_FEATURES 0x00000007U
#define CPUID_LEAF_EXTENDED_MAX 0x80000000U
#define CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES 0x80000001U
#define CPUID_LEAF_ADDRESS_WIDTH 0x80000008U

#define CPUID_FEATURE_TSC BIT(4)
#define CPUID_FEATURE_APIC BIT(9)
#define CPUID_FEATURE_PAT BIT(16)
#define CPUID_FEATURE_CLFLUSH BIT(19)
#define CPUID_FEATURE_FXSR BIT(24)
#define CPUID_FEATURE_SSE BIT(25)
#define CPUID_FEATURE_X2APIC BIT(21)
#define CPUID_FEATURE_RDRAND BIT(30)
#define CPUID_EXTENDED_FEATURE_RDSEED BIT(18)
#define CPUID_EXTENDED_FEATURE_CLFLUSHOPT BIT(23)
#define CPUID_EXTENDED_FEATURE_CLWB BIT(24)
#define CPUID_EXTENDED_PROCESSOR_FEATURE_NX BIT(20)
#define CPUID_EXTENDED_PROCESSOR_FEATURE_PDPE1GB BIT(26)

#define CR0_MONITOR_COPROCESSOR BIT(1)
#define CR0_EMULATE_COPROCESSOR BIT(2)
#define CR0_TASK_SWITCHED BIT(3)
#define CR0_NUMERIC_ERROR BIT(5)
#define CR0_WRITE_PROTECT BIT(16)
#define CR0_NOT_WRITE_THROUGH BIT(29)
#define CR0_CACHE_DISABLE BIT(30)

#define CR4_OS_FXSAVE BIT(9)
#define CR4_OS_UNMASKED_SIMD_EXCEPTIONS BIT(10)
#define CR4_LA57 BIT(12)

#define MSR_APIC_BASE 0x0000001b
#define MSR_IA32_PAT 0x00000277
#define MSR_FS_BASE 0xc0000100
#define MSR_GS_BASE 0xc0000101
#define MSR_KERN_GS_BASE 0xc0000102
#define MSR_EFER 0xc0000080

#define MSR_APIC_BASE_ENABLE_X2APIC BIT(10)
#define MSR_APIC_BASE_ENABLE_APIC BIT(11)
#define MSR_APIC_BASE_ADDRESS_MASK 0x0000000ffffff000ULL
#define EFER_LME BIT(8)
#define EFER_NXE BIT(11)

#ifndef __ASSEMBLER__

#define mb() asm volatile("mfence" ::: "memory")
#define wmb() asm volatile("sfence" ::: "memory")
#define rmb() asm volatile("lfence" ::: "memory")

static inline void io_cpuid_count(uint32_t leaf, uint32_t subleaf,
		uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
	uint32_t out_eax;
	uint32_t out_ebx;
	uint32_t out_ecx;
	uint32_t out_edx;
	asm volatile("xchgq %%rbx, %q1; cpuid; xchgq %%rbx, %q1"
		: "=a"(out_eax), "=&r"(out_ebx), "=c"(out_ecx), "=d"(out_edx)
		: "0"(leaf), "2"(subleaf)
		: "memory");
	*eax = out_eax;
	*ebx = out_ebx;
	*ecx = out_ecx;
	*edx = out_edx;
}

static inline void io_cpuid(uint32_t leaf, uint32_t *eax, uint32_t *ebx,
		uint32_t *ecx, uint32_t *edx) {
	io_cpuid_count(leaf, 0, eax, ebx, ecx, edx);
}

static inline uint32_t io_cpuid_max(uint32_t base) {
	uint32_t eax;
	uint32_t ebx;
	uint32_t ecx;
	uint32_t edx;
	io_cpuid(base, &eax, &ebx, &ecx, &edx);
	return eax;
}

static inline void
mmio_write8(uintptr_t base, ptrdiff_t byte_off, uint8_t val) {
	*((volatile uint8_t *)(base + byte_off)) = val;
}
static inline void
mmio_write16(uintptr_t base, ptrdiff_t byte_off, uint16_t val) {
	*((volatile uint16_t *)(base + byte_off)) = val;
}
static inline void
mmio_write32(uintptr_t base, ptrdiff_t byte_off, uint32_t val) {
	*((volatile uint32_t *)(base + byte_off)) = val;
}
static inline void
mmio_write64(uintptr_t base, ptrdiff_t byte_off, uint64_t val) {
	*((volatile uint64_t *)(base + byte_off)) = val;
}
static inline uint8_t mmio_read8(uintptr_t base, ptrdiff_t byte_off) {
	return *((volatile uint8_t *)(base + byte_off));
}
static inline uint16_t mmio_read16(uintptr_t base, ptrdiff_t byte_off) {
	return *((volatile uint16_t *)(base + byte_off));
}
static inline uint32_t mmio_read32(uintptr_t base, ptrdiff_t byte_off) {
	return *((volatile uint32_t *)(base + byte_off));
}
static inline uint64_t mmio_read64(uintptr_t base, ptrdiff_t byte_off) {
	return *((volatile uint64_t *)(base + byte_off));
}

static inline void io_write8(uint16_t port, uint8_t val) {
	asm volatile("outb %0, %1" : : "a"(val), "d"(port));
}
static inline void io_write16(uint16_t port, uint16_t val) {
	asm volatile("outw %0, %1" : : "a"(val), "d"(port));
}
static inline void io_write32(uint16_t port, uint32_t val) {
	asm volatile("outl %0, %1" : : "a"(val), "d"(port));
}

static inline uint8_t io_read8(uint16_t port) {
	uint8_t val;
	asm volatile("inb %1, %0" : "=a"(val) : "d"(port));
	return val;
}
static inline uint16_t io_read16(uint16_t port) {
	uint16_t val;
	asm volatile("inw %1, %0" : "=a"(val) : "d"(port));
	return val;
}
static inline uint32_t io_read32(uint16_t port) {
	uint32_t val;
	asm volatile("inl %1, %0" : "=a"(val) : "d"(port));
	return val;
}

static inline void io_wrmsr(uint32_t msr, uint64_t val) {
	uint32_t lo = (uint32_t)val, hi = (uint32_t)(val >> 32);
	asm volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(msr));
}
static inline uint64_t io_rdmsr(uint32_t msr) {
	uint32_t lo, hi;
	asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((uint64_t)hi << 32) | lo;
}

#endif
