#include <kernel/vtd_allowing_domain.h>
#include <kernel/vtd_boot_rmrr.h>

#include <utils/memutils.h>
#include <zero/errno.h>

#define REQUESTER_BIT(i) (UINT32_C(1) << (i))

static bool terminal(const vtd_allowing_domain_t *domain) {
	return domain->state == VTD_ALLOWING_DOMAIN_QUARANTINED
		|| domain->state == VTD_ALLOWING_DOMAIN_RELEASED;
}

static int find_plan_requester(const vtd_allowing_domain_t *domain,
		uint16_t requester_id) {
	for(size_t i = 0; i < domain->plan->requester_count; ++i) {
		const vtd_requester_plan_t *requester =
			&domain->plan->requesters[i];
		if(requester->unit_index == domain->unit
				&& requester->requester_id == requester_id)
			return 0;
	}
	return -ENODEV;
}

static int validate_deferred_audit(const vtd_allowing_domain_t *domain,
		uint16_t requester_id, const vtd_requester_audit_t *audit) {
	if(!audit) return -EINVAL;
	if(audit->topology_generation != domain->plan->topology_generation)
		return -ESTALE;
	if(audit->unit_index != domain->unit) return -ENODEV;
	if(audit->requester_id != requester_id) return -EINVAL;
	const pci_function_location_t *location = &audit->function.location;
	const vtd_unit_profile_t *unit = &domain->plan->units[domain->unit];
	if(location->segment != unit->segment) return -ENODEV;
	if(location->bus != (uint8_t)(requester_id >> 8)) return -EINVAL;
	uint8_t devfn = (uint8_t)(((uint8_t)location->device << 3)
		| location->function);
	if(devfn != (uint8_t)requester_id) return -EINVAL;
	return 0;
}

static int requester_owner_acquire(vtd_allowing_domain_pool_t *pool,
		size_t unit, uint16_t requester_id, uint16_t domain_id) {
	if(!pool || unit >= DMAR_MAX_DRHDS) return -EINVAL;
	vtd_allowing_requester_owner_t *owners =
		pool->requester_owner[unit];
	size_t empty = VTD_ALLOWING_DOMAIN_POOL_REQUESTERS;
	for(size_t i = 0; i < VTD_ALLOWING_DOMAIN_POOL_REQUESTERS; ++i) {
		if(owners[i].domain_id == 0) {
			if(empty == VTD_ALLOWING_DOMAIN_POOL_REQUESTERS)
				empty = i;
			continue;
		}
		if(owners[i].requester_id != requester_id) continue;
		if(owners[i].domain_id == domain_id) return 0;
		return -EBUSY;
	}
	if(empty == VTD_ALLOWING_DOMAIN_POOL_REQUESTERS) return -ENOSPC;
	owners[empty].requester_id = requester_id;
	owners[empty].domain_id = domain_id;
	return 0;
}

static void requester_owner_release(vtd_allowing_domain_pool_t *pool,
		size_t unit, uint16_t requester_id, uint16_t domain_id) {
	if(!pool || unit >= DMAR_MAX_DRHDS) return;
	vtd_allowing_requester_owner_t *owners =
		pool->requester_owner[unit];
	for(size_t i = 0; i < VTD_ALLOWING_DOMAIN_POOL_REQUESTERS; ++i) {
		if(owners[i].domain_id == domain_id
				&& owners[i].requester_id == requester_id) {
			owners[i] = (vtd_allowing_requester_owner_t) {0};
			return;
		}
	}
}

static bool owner_matches(const vtd_allowing_domain_t *domain,
		uint64_t owner_generation) {
	return owner_generation != 0
		&& owner_generation == domain->owner_generation;
}

static int allocate_domain_id(vtd_allowing_domain_pool_t *pool,
		const vtd_activation_plan_t *plan, size_t unit,
		uint16_t *out_domain_id) {
	const vtd_unit_profile_t *profile = &plan->units[unit];
	uint32_t next = pool->next_domain_id[unit];
	if(next < 2U) next = 2U;
	for(;;) {
		if(next == profile->blocked_domain_id) next++;
		if(next >= profile->domain_count || next > UINT16_MAX)
			return -ENOSPC;
		if(!vtd_boot_rmrr_domain_id_reserved((uint16_t)next))
			break;
		next++;
	}
	pool->next_domain_id[unit] = next + 1U;
	*out_domain_id = (uint16_t)next;
	return 0;
}

int vtd_allowing_domain_init(vtd_allowing_domain_t *domain,
		vtd_allowing_domain_pool_t *pool,
		const vtd_activation_plan_t *plan, size_t unit,
		uint64_t owner_generation,
		const vtd_table_page_allocator_t *allocator,
		const vtd_allowing_backend_t *backend) {
	if(!domain || !pool) return -EINVAL;
	if(domain->state != 0
			&& domain->state != VTD_ALLOWING_DOMAIN_RELEASED)
		return -EBUSY;
	if(domain->state == 0
			&& (domain->table.page_count != 0
				|| domain->requester_count != 0))
		return -EBUSY;
	memset(domain, 0, sizeof(*domain));
	if(!plan || !backend || !allocator || !allocator->allocate
			|| !allocator->free || plan->unit_count == 0
			|| plan->unit_count > DMAR_MAX_DRHDS
			|| unit >= plan->unit_count || owner_generation == 0
			|| !plan->legacy_mode
			|| plan->topology_generation == 0
			|| (plan->requester_audit_deferred
				&& plan->requester_count != 0)
			|| plan->requester_count > VTD_ALLOWING_DOMAIN_POOL_REQUESTERS)
		return -EINVAL;
	const vtd_unit_profile_t *profile = &plan->units[unit];
	if(!backend->install_context || !backend->block_context
			|| !backend->invalidate_context
			|| !backend->invalidate_iotlb)
		return -EINVAL;
	if(profile->table_writeback_required && !backend->publish_table)
		return -ENOTSUP;
	int ret = vtd_sl_table_init(&domain->table, plan, unit, allocator);
	if(ret != 0) return ret;
	uint16_t domain_id = 0;
	ret = allocate_domain_id(pool, plan, unit, &domain_id);
	if(ret != 0) {
		vtd_sl_table_destroy(&domain->table);
		memset(domain, 0, sizeof(*domain));
		return ret;
	}
	uintptr_t root = vtd_sl_table_root_physical(&domain->table);
	ret = vtd_allowing_context_build(profile, domain_id, root,
		&domain->context_low, &domain->context_high);
	if(ret != 0) {
		vtd_sl_table_destroy(&domain->table);
		memset(domain, 0, sizeof(*domain));
		return ret;
	}
	domain->pool = pool;
	domain->plan = plan;
	domain->unit = unit;
	domain->domain_id = domain_id;
	domain->owner_generation = owner_generation;
	domain->backend = *backend;
	domain->state = VTD_ALLOWING_DOMAIN_CREATED;
	return 0;
}

int vtd_allowing_domain_attach(vtd_allowing_domain_t *domain,
		uint16_t requester_id, const vtd_requester_audit_t *audit,
		uint64_t owner_generation) {
	if(!domain || !domain->plan) return -EINVAL;
	if(terminal(domain)
			|| (domain->state != VTD_ALLOWING_DOMAIN_CREATED
				&& domain->state != VTD_ALLOWING_DOMAIN_ATTACHED))
		return -EPERM;
	if(!owner_matches(domain, owner_generation)) return -EKEYREVOKED;
	int ret;
	if(domain->plan->requester_audit_deferred) {
		ret = validate_deferred_audit(domain, requester_id, audit);
		if(ret != 0) return ret;
	} else {
		if(audit != NULL) return -EINVAL;
		ret = find_plan_requester(domain, requester_id);
		if(ret != 0) return ret;
	}
	for(uint32_t i = 0; i < domain->requester_count; ++i)
		if(domain->requester_ids[i] == requester_id) return -EEXIST;
	if(domain->requester_count >= VTD_ALLOWING_DOMAIN_MAX_REQUESTERS)
		return -ENOSPC;
	ret = requester_owner_acquire(domain->pool, domain->unit,
		requester_id, domain->domain_id);
	if(ret != 0) return ret;
	domain->requester_ids[domain->requester_count++] = requester_id;
	domain->state = VTD_ALLOWING_DOMAIN_ATTACHED;
	return 0;
}

int vtd_allowing_domain_detach(vtd_allowing_domain_t *domain,
		uint16_t requester_id, uint64_t owner_generation) {
	if(!domain || !domain->plan) return -EINVAL;
	if(terminal(domain)
			|| (domain->state != VTD_ALLOWING_DOMAIN_ATTACHED
				&& domain->state != VTD_ALLOWING_DOMAIN_BLOCKED))
		return -EPERM;
	if(!owner_matches(domain, owner_generation)) return -EKEYREVOKED;
	for(uint32_t i = 0; i < domain->requester_count; ++i) {
		if(domain->requester_ids[i] != requester_id) continue;
		requester_owner_release(domain->pool, domain->unit,
			requester_id, domain->domain_id);
		for(uint32_t j = i; j + 1U < domain->requester_count; ++j)
			domain->requester_ids[j] =
				domain->requester_ids[j + 1U];
		domain->requester_count--;
		domain->requester_ids[domain->requester_count] = 0;
		if(domain->requester_count == 0
				&& domain->state == VTD_ALLOWING_DOMAIN_ATTACHED)
			domain->state = VTD_ALLOWING_DOMAIN_CREATED;
		return 0;
	}
	return -ENOENT;
}

int vtd_allowing_domain_map(vtd_allowing_domain_t *domain, uint64_t iova,
		uintptr_t physical, dma_iova_direction_t direction,
		uint64_t owner_generation) {
	if(!domain || !domain->plan) return -EINVAL;
	if(terminal(domain) || domain->state != VTD_ALLOWING_DOMAIN_CREATED)
		return -EPERM;
	if(!owner_matches(domain, owner_generation)) return -EKEYREVOKED;
	return vtd_sl_table_map(&domain->table, iova, physical, direction);
}

int vtd_allowing_domain_unmap(vtd_allowing_domain_t *domain, uint64_t iova,
		uint64_t owner_generation) {
	if(!domain || !domain->plan) return -EINVAL;
	if(terminal(domain)) return -EPERM;
	if(domain->state != VTD_ALLOWING_DOMAIN_CREATED
			&& domain->state != VTD_ALLOWING_DOMAIN_ATTACHED
			&& domain->state != VTD_ALLOWING_DOMAIN_BLOCKED)
		return -EPERM;
	if(!owner_matches(domain, owner_generation)) return -EKEYREVOKED;
	return vtd_sl_table_unmap(&domain->table, iova);
}

static void receipt_reset(vtd_allowing_domain_receipt_t *receipt) {
	memset(receipt, 0, sizeof(*receipt));
}

static void record_failure(vtd_allowing_domain_t *domain,
		vtd_allowing_domain_step_t step, int error) {
	if(domain->receipt.first_error == 0) {
		domain->receipt.first_error = error;
		domain->receipt.failed_step = (uint8_t)step;
	}
}

static int cleanup_after_allow_failure(vtd_allowing_domain_t *domain) {
	int cleanup_error = 0;
	for(uint32_t i = 0; i < domain->requester_count; ++i) {
		if(!(domain->receipt.requester_attempted_mask
				& REQUESTER_BIT(i)))
			continue;
		int ret = domain->backend.block_context(
			domain->backend.private, domain->unit,
			domain->requester_ids[i], domain->domain_id);
		if(ret == 0) {
			domain->receipt.requester_blocked_mask |= REQUESTER_BIT(i);
			continue;
		}
		domain->receipt.requester_cleanup_failed_mask |= REQUESTER_BIT(i);
		if(cleanup_error == 0) cleanup_error = ret;
	}
	int ret = domain->backend.invalidate_context(
		domain->backend.private, domain->unit);
	if(ret == 0)
		domain->receipt.context_invalidated = true;
	else if(cleanup_error == 0)
		cleanup_error = ret;
	ret = domain->backend.invalidate_iotlb(domain->backend.private,
		domain->unit, domain->domain_id);
	if(ret == 0)
		domain->receipt.iotlb_invalidated = true;
	else if(cleanup_error == 0)
		cleanup_error = ret;
	domain->receipt.cleanup_error = cleanup_error;
	domain->receipt.cleanup_failed = cleanup_error != 0;
	return cleanup_error;
}

int vtd_allowing_domain_allow(vtd_allowing_domain_t *domain,
		uint64_t owner_generation) {
	if(!domain || !domain->plan) return -EINVAL;
	if(terminal(domain)) return -EPERM;
	if(!owner_matches(domain, owner_generation)) return -EKEYREVOKED;
	if(domain->state == VTD_ALLOWING_DOMAIN_ALLOWING) return -EALREADY;
	if(domain->state != VTD_ALLOWING_DOMAIN_ATTACHED) return -EPERM;
	if(domain->requester_count == 0
			|| domain->table.mapping_count == 0)
		return -EINVAL;
	receipt_reset(&domain->receipt);
	const vtd_unit_profile_t *profile =
		&domain->plan->units[domain->unit];
	if(profile->table_writeback_required) {
		int ret = domain->backend.publish_table(
			domain->backend.private, &domain->table);
		if(ret != 0) {
			record_failure(domain,
				VTD_ALLOWING_STEP_PUBLISH_TABLE, ret);
			domain->state = VTD_ALLOWING_DOMAIN_QUARANTINED;
			return ret;
		}
		domain->receipt.publish_done = true;
	}
	for(uint32_t i = 0; i < domain->requester_count; ++i) {
		domain->receipt.requester_attempted_mask |= REQUESTER_BIT(i);
		int ret = domain->backend.install_context(
			domain->backend.private, domain->unit,
			domain->requester_ids[i], domain->domain_id,
			domain->context_low, domain->context_high);
		if(ret != 0) {
			record_failure(domain,
				VTD_ALLOWING_STEP_INSTALL_CONTEXT, ret);
			int cleanup_error =
				cleanup_after_allow_failure(domain);
			domain->state = cleanup_error == 0
				? VTD_ALLOWING_DOMAIN_ATTACHED
				: VTD_ALLOWING_DOMAIN_QUARANTINED;
			return ret;
		}
		domain->receipt.requester_installed_mask |= REQUESTER_BIT(i);
	}
	int ret = domain->backend.invalidate_context(
		domain->backend.private, domain->unit);
	if(ret != 0) {
		record_failure(domain,
			VTD_ALLOWING_STEP_INVALIDATE_CONTEXT, ret);
		int cleanup_error = cleanup_after_allow_failure(domain);
		domain->state = cleanup_error == 0
			? VTD_ALLOWING_DOMAIN_ATTACHED
			: VTD_ALLOWING_DOMAIN_QUARANTINED;
		return ret;
	}
	domain->receipt.context_invalidated = true;
	ret = domain->backend.invalidate_iotlb(domain->backend.private,
		domain->unit, domain->domain_id);
	if(ret != 0) {
		record_failure(domain,
			VTD_ALLOWING_STEP_INVALIDATE_IOTLB, ret);
		int cleanup_error = cleanup_after_allow_failure(domain);
		domain->state = cleanup_error == 0
			? VTD_ALLOWING_DOMAIN_ATTACHED
			: VTD_ALLOWING_DOMAIN_QUARANTINED;
		return ret;
	}
	domain->receipt.iotlb_invalidated = true;
	domain->state = VTD_ALLOWING_DOMAIN_ALLOWING;
	return 0;
}

int vtd_allowing_domain_block(vtd_allowing_domain_t *domain,
		uint64_t owner_generation) {
	if(!domain || !domain->plan) return -EINVAL;
	if(terminal(domain) || domain->state != VTD_ALLOWING_DOMAIN_ALLOWING)
		return -EPERM;
	if(!owner_matches(domain, owner_generation)) return -EKEYREVOKED;
	receipt_reset(&domain->receipt);
	int first_error = 0;
	bool block_failed = false;
	for(uint32_t i = 0; i < domain->requester_count; ++i) {
		domain->receipt.requester_block_attempted_mask |= REQUESTER_BIT(i);
		int ret = domain->backend.block_context(
			domain->backend.private, domain->unit,
			domain->requester_ids[i], domain->domain_id);
		if(ret != 0) {
			if(first_error == 0) first_error = ret;
			block_failed = true;
			continue;
		}
		domain->receipt.requester_blocked_mask |= REQUESTER_BIT(i);
	}
	int ret = domain->backend.invalidate_context(
		domain->backend.private, domain->unit);
	if(ret == 0)
		domain->receipt.context_invalidated = true;
	else if(first_error == 0)
		first_error = ret;
	ret = domain->backend.invalidate_iotlb(domain->backend.private,
		domain->unit, domain->domain_id);
	if(ret == 0)
		domain->receipt.iotlb_invalidated = true;
	else if(first_error == 0)
		first_error = ret;
	if(first_error != 0) {
		record_failure(domain, block_failed
			? VTD_ALLOWING_STEP_BLOCK_CONTEXT
			: (domain->receipt.context_invalidated
				? VTD_ALLOWING_STEP_INVALIDATE_IOTLB
				: VTD_ALLOWING_STEP_INVALIDATE_CONTEXT),
			first_error);
		domain->state = VTD_ALLOWING_DOMAIN_QUARANTINED;
		return first_error;
	}
	domain->state = VTD_ALLOWING_DOMAIN_BLOCKED;
	return 0;
}

int vtd_allowing_domain_destroy(vtd_allowing_domain_t *domain,
		uint64_t owner_generation) {
	if(!domain || !domain->plan) return -EINVAL;
	if(domain->state == VTD_ALLOWING_DOMAIN_RELEASED) return 0;
	if(!owner_matches(domain, owner_generation)) return -EKEYREVOKED;
	if(terminal(domain)
			|| domain->state == VTD_ALLOWING_DOMAIN_ALLOWING
			|| domain->requester_count != 0
			|| domain->table.mapping_count != 0)
		return -EBUSY;
	vtd_sl_table_destroy(&domain->table);
	domain->requester_ids[0] = 0;
	domain->state = VTD_ALLOWING_DOMAIN_RELEASED;
	return 0;
}

vtd_allowing_domain_state_t vtd_allowing_domain_state(
		const vtd_allowing_domain_t *domain) {
	return domain ? domain->state : VTD_ALLOWING_DOMAIN_QUARANTINED;
}

uint32_t vtd_allowing_domain_requester_count(
		const vtd_allowing_domain_t *domain) {
	return domain ? domain->requester_count : 0;
}

int vtd_allowing_domain_receipt_read(const vtd_allowing_domain_t *domain,
		vtd_allowing_domain_receipt_t *receipt) {
	if(!domain || !receipt) return -EINVAL;
	*receipt = domain->receipt;
	return 0;
}
