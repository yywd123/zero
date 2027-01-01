#pragma once

#include <kernel/vtd.h>
#include <kernel/vtd_allowing_domain.h>

/*
 * Boot display RMRR preserve：在 VT-d activation 前，把 DMAR RMRR 覆盖的
 * display-class endpoint 放进独立的 identity allowing domain，只映射 RMRR
 * 声明的物理范围，待后续 driver takeover 时替换/撤销。
 */
int vtd_boot_rmrr_prepare(const vtd_activation_plan_t *plan,
		const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci);
int vtd_boot_rmrr_install(const vtd_activation_plan_t *plan,
		vtd_table_storage_t *storage);
int vtd_boot_rmrr_publish(const vtd_table_publisher_t *publisher);
void vtd_boot_rmrr_reset(void);
unsigned vtd_boot_rmrr_entry_count(void);
bool vtd_boot_rmrr_domain_id_reserved(uint16_t domain_id);
bool vtd_boot_rmrr_context_matches(size_t unit_index, uint16_t requester_id,
		uint64_t low, uint64_t high);
void vtd_boot_rmrr_note_replaced(size_t unit_index, uint16_t requester_id);
int vtd_boot_rmrr_retire(size_t unit_index, uint16_t requester_id,
		const vtd_allowing_backend_t *backend);
