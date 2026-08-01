#include <string.h>
#include <pthread.h>

#include <kernel/physical_resource_registry.h>

#include "test.h"

static physical_resource_identity_t registry_identity(uint8_t value) {
	physical_resource_identity_t identity = {0};
	identity.bytes[0] = value;
	identity.bytes[15] = value ^ 0x5a;
	return identity;
}

static physical_resource_publication_t publication(uint8_t identity_value,
		uint64_t resource_identity, uint64_t base, uint32_t cache_policy) {
	return (physical_resource_publication_t) {
		.device_identity = registry_identity(identity_value),
		.device_generation = 7,
		.resource_identity = resource_identity,
		.physical_base = base,
		.length = MEM_4K,
		.page_granularity = MEM_4K,
		.cache_policy = cache_policy,
		.flags = PHYSICAL_RESOURCE_FLAG_TEST_ONLY
			| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE,
	};
}

typedef struct registry_publish_context {
	physical_resource_publication_t publication;
	int result;
} registry_publish_context_t;

static void *registry_publish_worker(void *argument) {
	registry_publish_context_t *context = argument;
	context->result = physical_resource_registry_publish(&context->publication);
	return NULL;
}

bool physical_resource_registry_test(void) {
	physical_resource_registry_test_reset();
	TEST_CHECK(physical_resource_registry_protect(0x100000, 2 * MEM_4K,
		PHYSICAL_RESOURCE_PROTECTED_RAM | PHYSICAL_RESOURCE_PROTECTED_BUDDY) == 0);
	physical_resource_publication_t ram = publication(1, 11, 0x100000,
		PHYSICAL_RESOURCE_CACHE_UC);
	TEST_CHECK(physical_resource_registry_publish(&ram) == -EPERM);
	TEST_CHECK(physical_resource_registry_protect(UINT64_MAX - MEM_4K + 1,
		MEM_4K, PHYSICAL_RESOURCE_PROTECTED_FIRMWARE) == 0);
	physical_resource_publication_t top = publication(1, 12,
		UINT64_MAX - MEM_4K + 1, PHYSICAL_RESOURCE_CACHE_UC);
	TEST_CHECK(physical_resource_registry_publish(&top) == -EPERM);
	physical_resource_publication_t below_top = publication(1, 13,
		UINT64_MAX - 2 * MEM_4K + 1, PHYSICAL_RESOURCE_CACHE_UC);
	TEST_CHECK(physical_resource_registry_publish(&below_top) == 0);
	TEST_CHECK(physical_resource_registry_protect(0x20000000, MEM_2M,
		PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS) == 0);
	physical_resource_publication_t fixture = publication(1, 14, 0x20000000,
		PHYSICAL_RESOURCE_CACHE_UC);
	TEST_CHECK(physical_resource_registry_publish(&fixture) == 0);
	physical_resource_publication_t dereferenceable = fixture;
	dereferenceable.device_identity = registry_identity(4);
	dereferenceable.resource_identity = 15;
	dereferenceable.flags = 0;
	dereferenceable.physical_base += MEM_4K;
	TEST_CHECK(physical_resource_registry_publish(&dereferenceable) == -EPERM);
	TEST_CHECK(physical_resource_registry_protect(fixture.physical_base,
		fixture.length, PHYSICAL_RESOURCE_PROTECTED_FIRMWARE) == 0);
	physical_resource_publication_t firmware_fixture = fixture;
	firmware_fixture.device_identity = registry_identity(5);
	firmware_fixture.resource_identity = 16;
	TEST_CHECK(physical_resource_registry_publish(&firmware_fixture) == -EPERM);

	physical_resource_publication_t first = publication(2, 22, 0x40000000,
		PHYSICAL_RESOURCE_CACHE_UC);
	TEST_CHECK(physical_resource_registry_publish(&first) == 0);
	physical_resource_publication_t overlap = publication(3, 33, 0x40000000,
		PHYSICAL_RESOURCE_CACHE_UC);
	TEST_CHECK(physical_resource_registry_publish(&overlap) == -EEXIST);
	overlap.cache_policy = PHYSICAL_RESOURCE_CACHE_WC;
	TEST_CHECK(physical_resource_registry_publish(&overlap) == -EADDRINUSE);

	physical_resource_mmio_request_t descriptor = {
		.resource_identity = first.resource_identity,
		.physical_base = first.physical_base,
		.length = first.length,
		.flags = first.flags,
		.page_granularity = first.page_granularity,
		.cache_policy = first.cache_policy,
	};
	physical_resource_claim_t claim;
	TEST_CHECK(physical_resource_registry_claim_mmio(&first.device_identity, 7,
		&descriptor, &claim) == 0);
	physical_resource_publication_t advanced = first;
	advanced.device_generation = 8;
	TEST_CHECK(physical_resource_registry_publish(&advanced) == 0);
	TEST_CHECK(physical_resource_registry_validate_claim(&claim) == -ESTALE);
	advanced.device_generation = 9;
	advanced.physical_base += MEM_4K;
	TEST_CHECK(physical_resource_registry_publish(&advanced) == -EPERM);
	TEST_CHECK(physical_resource_registry_claim_mmio(&first.device_identity, 7,
		&descriptor, &claim) == -ESTALE);
	descriptor.physical_base = first.physical_base;
	TEST_CHECK(physical_resource_registry_claim_mmio(&first.device_identity, 8,
		&descriptor, &claim) == 0);
	descriptor.cache_policy = PHYSICAL_RESOURCE_CACHE_WC;
	TEST_CHECK(physical_resource_registry_claim_mmio(&first.device_identity, 8,
		&descriptor, &claim) == -EPERM);
	descriptor.cache_policy = PHYSICAL_RESOURCE_CACHE_UC;
	TEST_CHECK(physical_resource_registry_claim_mmio(&first.device_identity, 9,
		&descriptor, &claim) == -ESTALE);
	TEST_CHECK(physical_resource_registry_claim_mmio(&first.device_identity, 8,
		&descriptor, &claim) == 0);
	physical_resource_registry_test_reset();
	TEST_CHECK(physical_resource_registry_validate_claim(&claim) == -ESTALE);

	registry_publish_context_t contexts[16];
	pthread_t threads[16];
	for(size_t i = 0; i < 16; i++) {
		contexts[i] = (registry_publish_context_t) {
			.publication = publication((uint8_t)(i + 1), i + 1,
				0x50000000 + i * MEM_4K, PHYSICAL_RESOURCE_CACHE_UC),
			.result = -EINPROGRESS,
		};
		TEST_CHECK(pthread_create(&threads[i], NULL, registry_publish_worker,
			&contexts[i]) == 0);
	}
	for(size_t i = 0; i < 16; i++) {
		TEST_CHECK(pthread_join(threads[i], NULL) == 0);
		TEST_CHECK(contexts[i].result == 0);
		physical_resource_mmio_request_t concurrent_descriptor = {
			.resource_identity = contexts[i].publication.resource_identity,
			.physical_base = contexts[i].publication.physical_base,
			.length = contexts[i].publication.length,
			.flags = contexts[i].publication.flags,
			.page_granularity = contexts[i].publication.page_granularity,
			.cache_policy = contexts[i].publication.cache_policy,
		};
		TEST_CHECK(physical_resource_registry_claim_mmio(
			&contexts[i].publication.device_identity,
			contexts[i].publication.device_generation, &concurrent_descriptor,
			&claim) == 0);
	}
	return true;
}
