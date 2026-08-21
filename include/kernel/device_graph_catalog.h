#pragma once

#include <kernel/device_discovery.h>
#include <kernel/device_graph.h>

#define DEVICE_GRAPH_CATALOG_CLASS_PCI_SUMMARY_LOW UINT64_C(0x5043492d53554d)
#define DEVICE_GRAPH_CATALOG_CLASS_PCI_SUMMARY_HIGH UINT64_C(0x7a65726f2d7063)

int device_graph_catalog_publication(const device_graph_t *graph, size_t index,
		device_discovery_publication_t *publication);
