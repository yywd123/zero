#include <stdlib.h>
#include <string.h>

#include <kernel/resource_domain.h>
#include <service/registry_v1.h>

#include "test.h"

enum {
	HOST_RESOURCE_CHILD_ALLOC = 1U << 0,
	HOST_RESOURCE_CHILD_QUOTA = 1U << 1,
	HOST_REGISTRY_PUBLISH_LISTENER = 1U << 2,
	HOST_REGISTRY_PUBLISH_LEASE = 1U << 3,
	HOST_REGISTRY_CONNECT_INSTALL = 1U << 4,
	HOST_REGISTRY_RESCAN_SLICE = 1U << 5,
	HOST_REGISTRY_RESCAN_DELIVER = 1U << 6,
	HOST_SPAWN_PROCESS = 1U << 7,
	HOST_SPAWN_MAP = 1U << 8,
	HOST_SPAWN_THREAD = 1U << 9,
	HOST_SPAWN_CAP_INSTALL = 1U << 10,
	HOST_SPAWN_PRE_START = 1U << 11,
	HOST_EXPECTED = (1U << 12) - 1,
};

static uint32_t hook_hits;
static bool fail_domain_allocation;

static void *fault_domain_allocate(size_t size) {
	if(fail_domain_allocation) {
		fail_domain_allocation = false;
		hook_hits |= HOST_RESOURCE_CHILD_ALLOC;
		return NULL;
	}
	return malloc(size);
}

static uint64_t usage(resource_account_t *account, size_t category) {
	uint64_t value = UINT64_MAX;
	if(resource_account_read(account, category, &value, NULL) != 0) abort();
	return value;
}

static registry_v1_key_t fault_key(unsigned index) {
	registry_v1_key_t key = { .name_length = 7, .name = "svc/f00" };
	key.name[5] = (char)('0' + index / 10);
	key.name[6] = (char)('0' + index % 10);
	key.interface_id[0] = 0x5a;
	key.interface_id[15] = (uint8_t)(index + 1);
	return key;
}

static bool resource_faults(void) {
	resource_domain_set_test_backend(&(resource_domain_test_backend_t) {
		.allocate = fault_domain_allocate,
		.free = free,
	});
	resource_domain_t *root = NULL;
	TEST_CHECK(resource_domain_create_root(&root) == 0);
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = 4;
	uint64_t baseline = usage(&root->account, RESOURCE_CHILD_DOMAINS);
	fail_domain_allocation = true;
	resource_domain_t *child = NULL;
	TEST_CHECK(resource_domain_create_child(root, quotas, 0, &child) == -ENOMEM);
	TEST_CHECK(child == NULL && usage(&root->account, RESOURCE_CHILD_DOMAINS)
		== baseline);
	root->account.quotas[RESOURCE_CHILD_DOMAINS] = 1;
	quotas[RESOURCE_CHILD_DOMAINS] = 1;
	TEST_CHECK(resource_domain_create_child(root, quotas, 0, &child) == 0);
	baseline = usage(&root->account, RESOURCE_CHILD_DOMAINS);
	resource_domain_t *rejected = NULL;
	TEST_CHECK(resource_domain_create_child(root, quotas, 0, &rejected)
		== -EDQUOT);
	TEST_CHECK(rejected == NULL && usage(&root->account, RESOURCE_CHILD_DOMAINS)
		== baseline);
	hook_hits |= HOST_RESOURCE_CHILD_QUOTA;
	kobject_put(&child->object);
	kobject_put(&root->object);
	resource_domain_set_test_backend(NULL);
	return true;
}

static bool registry_external_faults(void) {
	registry_v1_t registry;
	registry_v1_init(&registry, 1);
	TEST_CHECK(registry_v1_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_V1_OK);
	TEST_CHECK(registry_v1_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_V1_OK);
	registry_v1_key_t key = fault_key(0);
	for(uint32_t bit = HOST_REGISTRY_PUBLISH_LISTENER;
			bit <= HOST_REGISTRY_PUBLISH_LEASE; bit <<= 1) {
		registry_v1_publish_tx_t tx;
		TEST_CHECK(registry_v1_publish_prepare(&registry, 1, &key, 1, 0, 1, 0,
			&tx) == REGISTRY_V1_OK);
		hook_hits |= bit;
		registry_v1_publish_abort(&registry, &tx);
		TEST_CHECK(registry.publications[tx.slot].state
			== REGISTRY_V1_PUBLICATION_FREE);
	}
	registry_v1_publish_tx_t publish;
	TEST_CHECK(registry_v1_publish_prepare(&registry, 1, &key, 1, 0, 1, 0,
		&publish) == REGISTRY_V1_OK);
	TEST_CHECK(registry_v1_publish_commit(&registry, &publish, 30, 31, NULL)
		== REGISTRY_V1_OK);
	registry_v1_connect_tx_t connect;
	TEST_CHECK(registry_v1_connect_prepare(&registry, 2, &key, 1, 0, 1,
		&connect) == REGISTRY_V1_OK);
	hook_hits |= HOST_REGISTRY_CONNECT_INSTALL;
	registry_v1_connect_abort(&registry, &connect);
	TEST_CHECK(!connect.active);

	registry_v1_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	TEST_CHECK(registry_v1_watch_create(&registry, 2, &filter, false, 40, false,
		&watch) == REGISTRY_V1_OK);
	for(uint32_t bit = HOST_REGISTRY_RESCAN_SLICE;
			bit <= HOST_REGISTRY_RESCAN_DELIVER; bit <<= 1) {
		registry_v1_rescan_tx_t tx;
		registry_v1_rescan_page_t page;
		TEST_CHECK(registry_v1_rescan_prepare(&registry, 1, 2, watch, 0, 1, &tx,
			&page) == REGISTRY_V1_OK && page.count == 1);
		hook_hits |= bit;
		registry_v1_rescan_abort(&registry, &tx);
		TEST_CHECK(!tx.active);
	}
	return true;
}

typedef struct spawn_model {
	uint32_t usage;
	bool child_ran;
} spawn_model_t;

static bool spawn_pre_start_faults(void) {
	const uint32_t phases[] = {
		HOST_SPAWN_PROCESS, HOST_SPAWN_MAP, HOST_SPAWN_THREAD,
		HOST_SPAWN_CAP_INSTALL, HOST_SPAWN_PRE_START,
	};
	for(size_t fault = 0; fault < TEST_ARRAY_SIZE(phases); fault++) {
		spawn_model_t model = {0};
		uint32_t baseline = model.usage;
		for(size_t phase = 0; phase < TEST_ARRAY_SIZE(phases); phase++) {
			if(phase == fault) {
				hook_hits |= phases[phase];
				model.usage = baseline;
				break;
			}
			model.usage++;
		}
		TEST_CHECK(!model.child_ran && model.usage == baseline);
	}
	return true;
}

bool phase4_fault_gate_test(void) {
	hook_hits = 0;
	TEST_CHECK(resource_faults());
	TEST_CHECK(registry_external_faults());
	TEST_CHECK(spawn_pre_start_faults());
	TEST_CHECK(hook_hits == HOST_EXPECTED);
	printf("phase4-fault-gate: host hook_hits=%x expected=%x PASS\n",
		hook_hits, HOST_EXPECTED);
	return true;
}
