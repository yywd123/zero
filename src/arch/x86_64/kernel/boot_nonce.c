#include <kernel/boot_nonce.h>

#include <kernel/io.h>

#define BOOT_NONCE_WORDS 2
#define BOOT_NONCE_ATTEMPTS_PER_WORD 16

enum boot_nonce_commit_state {
	BOOT_NONCE_UNINITIALIZED = 0,
	BOOT_NONCE_GENERATING = 1,
	BOOT_NONCE_COMMITTED_AVAILABLE = 2,
	BOOT_NONCE_COMMITTED_UNAVAILABLE = 3,
};

static uint32_t boot_nonce_state;
static x86_boot_nonce_source_t boot_nonce_source;
static uint64_t boot_nonce_words[BOOT_NONCE_WORDS];

static bool read_rdseed(uint64_t *value) {
	uint8_t success;
	asm volatile("rdseed %0; setc %1" : "=&r"(*value), "=qm"(success) : : "cc");
	return success != 0;
}

static bool read_rdrand(uint64_t *value) {
	uint8_t success;
	asm volatile("rdrand %0; setc %1" : "=&r"(*value), "=qm"(success) : : "cc");
	return success != 0;
}

static bool fill_nonce(uint64_t words[BOOT_NONCE_WORDS],
		bool (*read_word)(uint64_t *)) {
	for(size_t word = 0; word < BOOT_NONCE_WORDS; ++word) {
		bool available = false;
		for(size_t attempt = 0; attempt < BOOT_NONCE_ATTEMPTS_PER_WORD;
				++attempt) {
			if(read_word(&words[word])) {
				available = true;
				break;
			}
		}
		if(!available) return false;
	}
	return true;
}

static void generate_nonce(bool rdseed_supported,
		bool (*rdseed_reader)(uint64_t *), bool rdrand_supported,
		bool (*rdrand_reader)(uint64_t *)) {
	uint32_t expected = BOOT_NONCE_UNINITIALIZED;
	if(!__atomic_compare_exchange_n(&boot_nonce_state, &expected,
			BOOT_NONCE_GENERATING, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		return;

	uint64_t candidate[BOOT_NONCE_WORDS];
	bool available = false;
	x86_boot_nonce_source_t source = X86_BOOT_NONCE_SOURCE_NONE;

	if(rdseed_supported && fill_nonce(candidate, rdseed_reader)) {
			available = true;
			source = X86_BOOT_NONCE_SOURCE_RDSEED;
	}
	if(!available && rdrand_supported
			&& fill_nonce(candidate, rdrand_reader)) {
			available = true;
			source = X86_BOOT_NONCE_SOURCE_RDRAND;
	}

	if(available) {
		boot_nonce_words[0] = candidate[0];
		boot_nonce_words[1] = candidate[1];
		boot_nonce_source = source;
		__atomic_store_n(&boot_nonce_state,
			BOOT_NONCE_COMMITTED_AVAILABLE, __ATOMIC_RELEASE);
	} else {
		boot_nonce_source = X86_BOOT_NONCE_SOURCE_NONE;
		__atomic_store_n(&boot_nonce_state,
			BOOT_NONCE_COMMITTED_UNAVAILABLE, __ATOMIC_RELEASE);
	}
}

void x86_boot_nonce_init(void) {
	uint32_t eax;
	uint32_t ebx;
	uint32_t ecx;
	uint32_t edx;
	bool rdseed_supported = false;
	bool rdrand_supported = false;
	uint32_t max_basic = io_cpuid_max(CPUID_LEAF_BASIC_MAX);
	if(max_basic >= CPUID_LEAF_EXTENDED_FEATURES) {
		io_cpuid_count(CPUID_LEAF_EXTENDED_FEATURES, 0,
			&eax, &ebx, &ecx, &edx);
		rdseed_supported = (ebx & CPUID_EXTENDED_FEATURE_RDSEED) != 0;
	}
	if(max_basic >= CPUID_LEAF_FEATURES) {
		io_cpuid(CPUID_LEAF_FEATURES, &eax, &ebx, &ecx, &edx);
		rdrand_supported = (ecx & CPUID_FEATURE_RDRAND) != 0;
	}
	generate_nonce(rdseed_supported, read_rdseed,
		rdrand_supported, read_rdrand);
}

void x86_boot_nonce_snapshot(x86_boot_nonce_t *nonce) {
	uint32_t state = __atomic_load_n(&boot_nonce_state, __ATOMIC_ACQUIRE);
	if(state != BOOT_NONCE_COMMITTED_AVAILABLE) {
		*nonce = (x86_boot_nonce_t) {
			.status = X86_BOOT_NONCE_UNAVAILABLE,
			.source = X86_BOOT_NONCE_SOURCE_NONE,
		};
		return;
	}
	*nonce = (x86_boot_nonce_t) {
		.status = X86_BOOT_NONCE_AVAILABLE,
		.source = boot_nonce_source,
		.words = {boot_nonce_words[0], boot_nonce_words[1]},
	};
}

#ifdef ZERO_HOST_TEST
void x86_boot_nonce_test_reset(void) {
	boot_nonce_words[0] = 0;
	boot_nonce_words[1] = 0;
	boot_nonce_source = X86_BOOT_NONCE_SOURCE_NONE;
	__atomic_store_n(&boot_nonce_state, BOOT_NONCE_UNINITIALIZED,
		__ATOMIC_RELEASE);
}

void x86_boot_nonce_test_generate(bool rdseed_supported,
		x86_boot_nonce_test_reader_t rdseed_reader, bool rdrand_supported,
		x86_boot_nonce_test_reader_t rdrand_reader) {
	generate_nonce(rdseed_supported, rdseed_reader,
		rdrand_supported, rdrand_reader);
}
#endif
