#include <kernel/vtd_boot_rmrr.h>

#include <kernel/log.h>
#include <kernel/vtd_allowing.h>

#include <zero/errno.h>

#include <utils/memutils.h>

#define VTD_CONTEXT_PRESENT UINT64_C(1)
#define VTD_CONTEXT_DOMAIN_SHIFT 8U

#ifndef ZERO_HOST_TEST

#define VTD_BOOT_RMRR_MAX_ENTRIES 16U
#define VTD_BOOT_RMRR_MAX_RANGES 8U

typedef struct vtd_boot_rmrr_range {
	uint64_t base;
	uint64_t limit;
} vtd_boot_rmrr_range_t;

typedef struct vtd_boot_rmrr_entry {
	bool used;
	uint8_t unit_index;
	uint16_t domain_id;
	uint16_t requester;
	uint8_t range_count;
	bool installed;
	bool replaced;
	uint64_t context_low;
	uint64_t context_high;
	vtd_boot_rmrr_range_t ranges[VTD_BOOT_RMRR_MAX_RANGES];
	vtd_sl_table_t table;
} vtd_boot_rmrr_entry_t;

static vtd_boot_rmrr_entry_t g_entries[VTD_BOOT_RMRR_MAX_ENTRIES];
static unsigned g_entry_count;

void vtd_boot_rmrr_reset(void) {
	for(unsigned i = 0; i < g_entry_count; i++) {
		if(g_entries[i].table.page_count != 0)
			vtd_sl_table_destroy(&g_entries[i].table);
	}
	memset(g_entries, 0, sizeof(g_entries));
	g_entry_count = 0;
}

unsigned vtd_boot_rmrr_entry_count(void) {
	return g_entry_count;
}

bool vtd_boot_rmrr_domain_id_reserved(uint16_t domain_id) {
	for(unsigned i = 0; i < g_entry_count; i++)
		if(g_entries[i].used && g_entries[i].domain_id == domain_id)
			return true;
	return false;
}

bool vtd_boot_rmrr_context_matches(size_t unit_index, uint16_t requester_id,
		uint64_t low, uint64_t high) {
	for(unsigned i = 0; i < g_entry_count; i++) {
		vtd_boot_rmrr_entry_t *entry = &g_entries[i];
		if(entry->used && entry->installed
				&& entry->unit_index == unit_index
				&& entry->requester == requester_id
				&& entry->context_low == low
				&& entry->context_high == high)
			return true;
	}
	return false;
}

void vtd_boot_rmrr_note_replaced(size_t unit_index, uint16_t requester_id) {
	for(unsigned i = 0; i < g_entry_count; i++) {
		vtd_boot_rmrr_entry_t *entry = &g_entries[i];
		if(entry->used && entry->installed
				&& entry->unit_index == unit_index
				&& entry->requester == requester_id) {
			entry->replaced = true;
			return;
		}
	}
}

int vtd_boot_rmrr_retire(size_t unit_index, uint16_t requester_id,
		const vtd_allowing_backend_t *backend) {
	for(unsigned i = 0; i < g_entry_count; i++) {
		vtd_boot_rmrr_entry_t *entry = &g_entries[i];
		if(!entry->used || !entry->installed
				|| entry->unit_index != unit_index
				|| entry->requester != requester_id)
			continue;
		if(!entry->replaced) return 0;
		if(!backend || !backend->invalidate_context
				|| !backend->invalidate_iotlb)
			return -EINVAL;
		int ret = backend->invalidate_context(backend->private, unit_index);
		if(ret != 0) return ret;
		ret = backend->invalidate_iotlb(backend->private, unit_index,
			entry->domain_id);
		if(ret != 0) return ret;
		uint16_t old_domain_id = entry->domain_id;
		vtd_sl_table_destroy(&entry->table);
		memset(entry, 0, sizeof(*entry));
		printk("vtd: boot rmrr retired unit=%u requester=%04x domain=%u\n",
			(unsigned)unit_index, (unsigned)requester_id,
			(unsigned)old_domain_id);
		return 0;
	}
	return 0;
}

static vtd_boot_rmrr_entry_t *find_or_add_entry(uint8_t unit_index,
		uint16_t requester) {
	for(unsigned i = 0; i < g_entry_count; i++) {
		if(g_entries[i].used && g_entries[i].unit_index == unit_index
				&& g_entries[i].requester == requester)
			return &g_entries[i];
	}
	if(g_entry_count == VTD_BOOT_RMRR_MAX_ENTRIES) return NULL;
	vtd_boot_rmrr_entry_t *entry = &g_entries[g_entry_count];
	memset(entry, 0, sizeof(*entry));
	entry->used = true;
	entry->unit_index = unit_index;
	entry->domain_id = (uint16_t)(2U + g_entry_count);
	entry->requester = requester;
	g_entry_count++;
	return entry;
}

static bool range_valid(uint64_t base, uint64_t limit) {
	return base != 0 && (base & (VTD_SL_PAGE_SIZE - 1U)) == 0
		&& limit >= base
		&& (limit & (VTD_SL_PAGE_SIZE - 1U)) == VTD_SL_PAGE_SIZE - 1U;
}

int vtd_boot_rmrr_prepare(const vtd_activation_plan_t *plan,
		const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci) {
	if(!plan || !topology || !pci) return -EINVAL;
	vtd_boot_rmrr_reset();
	for(unsigned i = 0; i < topology->rmrr_count; i++) {
		const dmar_rmrr_t *rmrr = &topology->rmrrs[i];
		if(!range_valid(rmrr->base, rmrr->limit)) return -EINVAL;
		for(unsigned j = 0; j < rmrr->scope_count; j++) {
			const dmar_scope_t *scope = &rmrr->scopes[j];
			const pci_function_fact_t *target = NULL;
			int ret = pci_topology_resolve_by_steps(pci, rmrr->segment,
				scope->start_bus, scope->steps, scope->step_count,
				scope->type == DMAR_SCOPE_PCI_BRIDGE, &target);
			if(ret != 0) return ret;
			if(!target
					|| PCI_HEADER_TYPE(target->header_type)
						!= PCI_HEADER_TYPE_NORMAL)
				return -ENOTSUP;
			dmar_requester_proof_t proof;
			ret = dmar_resolve_boot_rmrr_requester(topology, pci, target,
				&proof);
			if(ret != 0) return ret;
			size_t unit = 0;
			while(unit < topology->drhd_count) {
				if(topology->drhds[unit].register_base
							== proof.drhd_register_base
						&& topology->drhds[unit].segment
							== proof.function.location.segment)
					break;
				unit++;
			}
			if(unit == topology->drhd_count) return -ENODEV;
			if(unit >= plan->unit_count || unit > UINT8_MAX) return -ENODEV;
			vtd_boot_rmrr_entry_t *entry = find_or_add_entry(
				(uint8_t)unit, proof.requester_id);
			if(!entry) return -ENOSPC;
			bool duplicate = false;
			for(unsigned k = 0; k < entry->range_count; k++)
				if(entry->ranges[k].base == rmrr->base
						&& entry->ranges[k].limit == rmrr->limit)
					duplicate = true;
			if(duplicate) continue;
			if(entry->range_count == VTD_BOOT_RMRR_MAX_RANGES)
				return -ENOSPC;
			entry->ranges[entry->range_count++] =
				(vtd_boot_rmrr_range_t) {
					.base = rmrr->base,
					.limit = rmrr->limit,
				};
		}
	}
	for(unsigned i = 0; i < g_entry_count; i++) {
		vtd_boot_rmrr_entry_t *entry = &g_entries[i];
		printk("vtd: boot rmrr preserve unit=%u domain=%u requester=%04x ranges=%u\n",
			(unsigned)entry->unit_index, (unsigned)entry->domain_id,
			(unsigned)entry->requester, (unsigned)entry->range_count);
		for(unsigned j = 0; j < entry->range_count; j++)
			printk("vtd: boot rmrr range unit=%u requester=%04x %016llx-%016llx\n",
				(unsigned)entry->unit_index,
				(unsigned)entry->requester,
				(unsigned long long)entry->ranges[j].base,
				(unsigned long long)entry->ranges[j].limit);
	}
	return 0;
}

int vtd_boot_rmrr_install(const vtd_activation_plan_t *plan,
		vtd_table_storage_t *storage) {
	if(!plan || !storage) return -EINVAL;
	if(storage->unit_count < plan->unit_count) return -EINVAL;
	int ret = 0;
	vtd_table_page_allocator_t allocator = vtd_table_page_allocator();
	for(unsigned i = 0; i < g_entry_count; i++) {
		vtd_boot_rmrr_entry_t *entry = &g_entries[i];
		if(!entry->used) continue;
		if(entry->unit_index >= plan->unit_count)
			return -EINVAL;
		ret = vtd_sl_table_init(&entry->table, plan,
			entry->unit_index, &allocator);
		if(ret != 0)
			goto fail;
		for(unsigned r = 0; r < entry->range_count; r++) {
			uint64_t address = entry->ranges[r].base;
			uint64_t limit = entry->ranges[r].limit;
			for(;;) {
				ret = vtd_sl_table_map(&entry->table, address,
					(uintptr_t)address,
					DMA_IOVA_DIR_BIDIRECTIONAL);
				if(ret != 0)
					goto fail;
				if(address > limit - VTD_SL_PAGE_SIZE)
					break;
				address += VTD_SL_PAGE_SIZE;
			}
		}
		uint64_t low = 0, high = 0;
		ret = vtd_allowing_context_build(
			&plan->units[entry->unit_index], entry->domain_id,
			vtd_sl_table_root_physical(&entry->table), &low, &high);
		if(ret != 0)
			goto fail;
		entry->context_low = low;
		entry->context_high = high;
		entry->installed = true;
		uint16_t requester = entry->requester;
		uint8_t bus = (uint8_t)(requester >> 8);
		uint8_t devfn = (uint8_t)requester;
		uint64_t *page = storage->virtual_address[
			entry->unit_index][1 + bus];
		if(!page) {
			ret = -EINVAL;
			goto fail;
		}
		uint64_t blocked_low = (uint64_t)storage->physical[
			entry->unit_index][VTD_BLOCKED_TABLE_PAGES - 1]
			| VTD_CONTEXT_PRESENT;
		uint64_t blocked_high =
			((uint64_t)plan->tables[entry->unit_index]
				.blocked_domain_id << VTD_CONTEXT_DOMAIN_SHIFT)
			| plan->units[entry->unit_index].context_aw;
		if(page[(size_t)devfn * 2U] != blocked_low
				|| page[(size_t)devfn * 2U + 1U] != blocked_high) {
			ret = -EIO;
			goto fail;
		}
		page[(size_t)devfn * 2U] = low;
		page[(size_t)devfn * 2U + 1U] = high;
	}
	return 0;
fail:
	vtd_boot_rmrr_reset();
	return ret;
}

int vtd_boot_rmrr_publish(const vtd_table_publisher_t *publisher) {
	for(unsigned i = 0; i < g_entry_count; i++) {
		vtd_boot_rmrr_entry_t *entry = &g_entries[i];
		if(!entry->used) continue;
		if(!(entry->unit_index < DMAR_MAX_DRHDS)) return -EINVAL;
		/* 非 coherent unit 的 publisher 缺失由普通 table publish
		 * 路径在进入这里之前拒绝；这里只负责已分配表页写回。 */
		if(!publisher || !publisher->writeback) continue;
		for(uint16_t page = 0; page < entry->table.page_count; page++) {
			int ret = publisher->writeback(publisher->private,
				entry->table.pages[page].virtual_address,
				VTD_SL_PAGE_SIZE);
			if(ret != 0) return ret;
		}
	}
	return 0;
}

#else

int vtd_boot_rmrr_prepare(const vtd_activation_plan_t *plan,
		const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci) {
	(void)plan; (void)topology; (void)pci;
	return 0;
}
int vtd_boot_rmrr_install(const vtd_activation_plan_t *plan,
		vtd_table_storage_t *storage) {
	(void)plan; (void)storage;
	return 0;
}
int vtd_boot_rmrr_publish(const vtd_table_publisher_t *publisher) {
	(void)publisher;
	return 0;
}
void vtd_boot_rmrr_reset(void) {}
unsigned vtd_boot_rmrr_entry_count(void) { return 0; }
bool vtd_boot_rmrr_domain_id_reserved(uint16_t domain_id) {
	(void)domain_id;
	return false;
}
bool vtd_boot_rmrr_context_matches(size_t unit_index, uint16_t requester_id,
		uint64_t low, uint64_t high) {
	(void)unit_index; (void)requester_id; (void)low; (void)high;
	return false;
}
void vtd_boot_rmrr_note_replaced(size_t unit_index, uint16_t requester_id) {
	(void)unit_index; (void)requester_id;
}
int vtd_boot_rmrr_retire(size_t unit_index, uint16_t requester_id,
		const vtd_allowing_backend_t *backend) {
	(void)unit_index; (void)requester_id; (void)backend;
	return 0;
}

#endif
