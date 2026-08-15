#pragma once

typedef enum x86_boot_nonce_status {
	X86_BOOT_NONCE_UNAVAILABLE = 0,
	X86_BOOT_NONCE_AVAILABLE = 1,
} x86_boot_nonce_status_t;

typedef enum x86_boot_nonce_source {
	X86_BOOT_NONCE_SOURCE_NONE = 0,
	X86_BOOT_NONCE_SOURCE_RDSEED = 1,
	X86_BOOT_NONCE_SOURCE_RDRAND = 2,
} x86_boot_nonce_source_t;

typedef struct x86_boot_nonce {
	x86_boot_nonce_status_t status;
	x86_boot_nonce_source_t source;
	uint64_t words[2];
} x86_boot_nonce_t;

void x86_boot_nonce_init(void);
void x86_boot_nonce_snapshot(x86_boot_nonce_t *nonce);

#ifdef ZERO_HOST_TEST
typedef bool (*x86_boot_nonce_test_reader_t)(uint64_t *value);
void x86_boot_nonce_test_reset(void);
void x86_boot_nonce_test_generate(bool rdseed_supported,
	x86_boot_nonce_test_reader_t rdseed_reader, bool rdrand_supported,
	x86_boot_nonce_test_reader_t rdrand_reader);
#endif
