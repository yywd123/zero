#pragma once

#include <kernel/device_graph.h>
#include <kernel/firmware/relation.h>

/* firmware provider的挂接入口。
 *
 * core的entity只存provider-neutral的firmware_attachment_t（provider_id/generation/key），
 * 解释acpi_pci_fact_t与firmware_pci_relation_t归本头声明的实现。 */

int device_graph_attach_firmware(device_graph_t *graph,
	uint64_t entity_id, const firmware_pci_relation_t *relation);
int device_graph_attach_acpi_fact(device_graph_t *graph,
	const acpi_pci_fact_t *firmware);
