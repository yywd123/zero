#include <kernel/boot_nonce.h>

#include "test.h"

static size_t seed_calls;
static size_t random_calls;
static bool generating_snapshot_unavailable;

static bool seed_partial(uint64_t *value) {
	++seed_calls;
	if(seed_calls == 1) {
		x86_boot_nonce_t snapshot;
		x86_boot_nonce_snapshot(&snapshot);
		generating_snapshot_unavailable =
			snapshot.status == X86_BOOT_NONCE_UNAVAILABLE;
		*value = 0xaaaaaaaaaaaaaaaaULL;
		return true;
	}
	return false;
}

static bool seed_at_bound(uint64_t *value) {
	++seed_calls;
	if(seed_calls == 16 || seed_calls == 32) {
		*value = seed_calls == 16
			? 0x1111111111111111ULL : 0x2222222222222222ULL;
		return true;
	}
	return false;
}

static bool seed_immediate(uint64_t *value) {
	++seed_calls;
	*value = seed_calls;
	return true;
}

static bool random_immediate(uint64_t *value) {
	++random_calls;
	*value = random_calls == 1
		? 0x3333333333333333ULL : 0x4444444444444444ULL;
	return true;
}

bool boot_nonce_test(void) {
	x86_boot_nonce_t nonce;
	x86_boot_nonce_test_reset();
	seed_calls = 0;
	random_calls = 0;
	generating_snapshot_unavailable = false;
	x86_boot_nonce_test_generate(true, seed_partial,
		true, random_immediate);
	x86_boot_nonce_snapshot(&nonce);
	TEST_CHECK(generating_snapshot_unavailable);
	TEST_CHECK(seed_calls == 17 && random_calls == 2);
	TEST_CHECK(nonce.status == X86_BOOT_NONCE_AVAILABLE
		&& nonce.source == X86_BOOT_NONCE_SOURCE_RDRAND);
	TEST_CHECK(nonce.words[0] == 0x3333333333333333ULL
		&& nonce.words[1] == 0x4444444444444444ULL);

	seed_calls = 0;
	x86_boot_nonce_test_generate(true, seed_immediate,
		false, random_immediate);
	x86_boot_nonce_snapshot(&nonce);
	TEST_CHECK(seed_calls == 0
		&& nonce.source == X86_BOOT_NONCE_SOURCE_RDRAND
		&& nonce.words[0] == 0x3333333333333333ULL);

	x86_boot_nonce_test_reset();
	seed_calls = 0;
	x86_boot_nonce_test_generate(true, seed_at_bound,
		false, random_immediate);
	x86_boot_nonce_snapshot(&nonce);
	TEST_CHECK(seed_calls == 32);
	TEST_CHECK(nonce.status == X86_BOOT_NONCE_AVAILABLE
		&& nonce.source == X86_BOOT_NONCE_SOURCE_RDSEED);
	TEST_CHECK(nonce.words[0] == 0x1111111111111111ULL
		&& nonce.words[1] == 0x2222222222222222ULL);

	x86_boot_nonce_test_reset();
	x86_boot_nonce_test_generate(false, seed_immediate,
		false, random_immediate);
	x86_boot_nonce_snapshot(&nonce);
	TEST_CHECK(nonce.status == X86_BOOT_NONCE_UNAVAILABLE
		&& nonce.source == X86_BOOT_NONCE_SOURCE_NONE
		&& nonce.words[0] == 0 && nonce.words[1] == 0);
	return true;
}
