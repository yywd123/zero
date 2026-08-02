#pragma once

#include <kernel/endpoint.h>
#include <kernel/process.h>
#include <kernel/waitset_core.h>

typedef struct waitset_private waitset_private_t;

int waitset_private_create(resource_account_t *account, uint32_t capacity,
	waitset_private_t **out_waitset);
bool waitset_private_try_get(waitset_private_t *waitset);
void waitset_private_put(waitset_private_t *waitset);
kobject_t *waitset_private_kobject(waitset_private_t *waitset);
waitset_private_t *waitset_private_from_kobject(kobject_t *object);

int waitset_private_add_endpoint(waitset_private_t *waitset, uint64_t id,
	endpoint_t *endpoint, endpoint_wait_kind_t kind,
	const endpoint_send_shape_t *shape);
int waitset_private_add_endpoint_authorized(waitset_private_t *waitset,
	uint64_t id, endpoint_t *endpoint, endpoint_wait_kind_t kind,
	const endpoint_send_shape_t *shape, capability_table_t *table,
	cap_handle_t handle, const capability_authority_ref_t *authority);
int waitset_private_add_process(waitset_private_t *waitset, uint64_t id,
	process_t *process);
int waitset_private_add_process_authorized(waitset_private_t *waitset,
	uint64_t id, process_t *process, capability_table_t *table,
	cap_handle_t handle, const capability_authority_ref_t *authority);
int waitset_private_remove(waitset_private_t *waitset, uint64_t id);

int waitset_private_wait_begin(waitset_private_t *waitset,
	waitset_core_wait_t **out_wait);
int waitset_private_wait_prepare(waitset_private_t *waitset,
	waitset_core_wait_t **out_wait);
int waitset_private_wait_arm(waitset_core_wait_t *wait);
int waitset_private_wait_scan(waitset_core_wait_t *wait,
	waitset_core_record_t *records, uint32_t capacity,
	waitset_core_scan_t *out_scan);
int waitset_private_wait_end(waitset_core_wait_t *wait,
	const waitset_core_scan_t *committed_scan);
int waitset_private_wait_end_retained(waitset_core_wait_t *wait,
	const waitset_core_scan_t *committed_scan);

#ifdef ZERO_HOST_TEST
typedef struct waitset_private_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
} waitset_private_test_backend_t;
void waitset_private_set_test_backend(
	const waitset_private_test_backend_t *backend);
#endif
