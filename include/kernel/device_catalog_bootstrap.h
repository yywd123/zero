#pragma once

#include <kernel/process.h>
#include <kernel/device_discovery.h>
#include <kernel/device_graph.h>

int device_catalog_bootstrap_init(process_t *production_process);
int device_catalog_bootstrap_publish(
	const device_discovery_publication_t *publication);
int device_catalog_bootstrap_publish_graph(const device_graph_t *graph,
		size_t reserved_slots);
int64_t device_catalog_bootstrap_open(process_t *process);
#ifdef ZERO_HOST_TEST
void device_catalog_bootstrap_test_reset(void);
#endif
