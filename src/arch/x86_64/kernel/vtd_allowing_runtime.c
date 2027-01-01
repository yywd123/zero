#include <kernel/vtd_allowing_runtime.h>
#include <kernel/vtd_boot_rmrr.h>

#include <zero/errno.h>

static int runtime_ready(vtd_allowing_runtime_t *runtime) {
	return runtime->ops.runtime_ready(runtime->ops.private, runtime->unit);
}

static int runtime_publish_table(void *private,
		const vtd_sl_table_t *table) {
	vtd_allowing_runtime_t *runtime = private;
	if(!runtime || !table) return -EINVAL;
	if(table->page_count == 0 || table->page_count > VTD_SL_TABLE_MAX_PAGES)
		return -EINVAL;
	const vtd_unit_profile_t *profile =
		&runtime->plan->units[runtime->unit];
	if(!profile->table_writeback_required) return 0;
	for(uint16_t i = 0; i < table->page_count; ++i) {
		const void *address = table->pages[i].virtual_address;
		if(!address) return -EINVAL;
		int ret = runtime->ops.writeback(runtime->ops.private, address,
			VTD_SL_PAGE_SIZE);
		if(ret != 0) return ret;
	}
	return 0;
}

static int runtime_install_context(void *private, size_t unit,
		uint16_t requester_id, uint16_t domain_id,
		uint64_t low, uint64_t high) {
	vtd_allowing_runtime_t *runtime = private;
	if(!runtime || unit != runtime->unit) return -EINVAL;
	if(!(low & UINT64_C(1)) || ((high >> 8) & UINT64_C(0xffff)) != domain_id
			|| domain_id == 0)
		return -EINVAL;
	int ret = runtime_ready(runtime);
	if(ret != 0) return ret;
	uint64_t blocked_low, blocked_high, current_low, current_high;
	ret = runtime->ops.blocked_context(runtime->ops.private, unit,
		requester_id, &blocked_low, &blocked_high);
	if(ret != 0) return ret;
	ret = runtime->ops.read_context(runtime->ops.private, unit,
		requester_id, &current_low, &current_high);
	if(ret != 0) return ret;
	if(current_low != blocked_low || current_high != blocked_high) {
		if(!vtd_boot_rmrr_context_matches(unit, requester_id,
				current_low, current_high))
			return -EIO;
	}
	ret = runtime->ops.write_context(runtime->ops.private, unit,
		requester_id, low, high);
	if(ret != 0) return ret;
	ret = runtime->ops.read_context(runtime->ops.private, unit,
		requester_id, &current_low, &current_high);
	if(ret != 0) return ret;
	return current_low == low && current_high == high ? 0 : -EIO;
}

static int runtime_block_context(void *private, size_t unit,
		uint16_t requester_id, uint16_t domain_id) {
	vtd_allowing_runtime_t *runtime = private;
	if(!runtime || unit != runtime->unit) return -EINVAL;
	if(domain_id == 0) return -EINVAL;
	int ret = runtime_ready(runtime);
	if(ret != 0) return ret;
	uint64_t current_low, current_high;
	ret = runtime->ops.read_context(runtime->ops.private, unit,
		requester_id, &current_low, &current_high);
	if(ret != 0) return ret;
	if(!(current_low & UINT64_C(1))
			|| ((current_high >> 8) & UINT64_C(0xffff)) != domain_id)
		return -EIO;
	uint64_t blocked_low, blocked_high;
	ret = runtime->ops.blocked_context(runtime->ops.private, unit,
		requester_id, &blocked_low, &blocked_high);
	if(ret != 0) return ret;
	ret = runtime->ops.write_context(runtime->ops.private, unit,
		requester_id, blocked_low, blocked_high);
	if(ret != 0) return ret;
	ret = runtime->ops.read_context(runtime->ops.private, unit,
		requester_id, &current_low, &current_high);
	if(ret != 0) return ret;
	return current_low == blocked_low && current_high == blocked_high
		? 0 : -EIO;
}

static int runtime_invalidate_context(void *private, size_t unit) {
	vtd_allowing_runtime_t *runtime = private;
	if(!runtime || unit != runtime->unit) return -EINVAL;
	int ret = runtime_ready(runtime);
	if(ret != 0) return ret;
	return runtime->ops.invalidate_context(runtime->ops.private, unit);
}

static int runtime_invalidate_iotlb(void *private, size_t unit,
		uint16_t domain_id) {
	vtd_allowing_runtime_t *runtime = private;
	if(!runtime || unit != runtime->unit) return -EINVAL;
	if(domain_id == 0) return -EINVAL;
	int ret = runtime_ready(runtime);
	if(ret != 0) return ret;
	return runtime->ops.invalidate_iotlb(runtime->ops.private, unit,
		domain_id);
}

int vtd_allowing_runtime_backend_init(vtd_allowing_runtime_t *runtime,
		const vtd_activation_plan_t *plan, size_t unit,
		const vtd_allowing_context_ops_t *ops,
		vtd_allowing_backend_t *backend) {
	if(!runtime || !plan || !ops || !backend || plan->unit_count == 0
			|| unit >= plan->unit_count
			|| !ops->runtime_ready || !ops->read_context
			|| !ops->write_context || !ops->blocked_context
			|| !ops->writeback || !ops->invalidate_context
			|| !ops->invalidate_iotlb)
		return -EINVAL;
	*runtime = (vtd_allowing_runtime_t) {
		.plan = plan,
		.unit = unit,
		.ops = *ops,
	};
	*backend = (vtd_allowing_backend_t) {
		.publish_table = runtime_publish_table,
		.install_context = runtime_install_context,
		.block_context = runtime_block_context,
		.invalidate_context = runtime_invalidate_context,
		.invalidate_iotlb = runtime_invalidate_iotlb,
		.private = runtime,
	};
	return 0;
}
