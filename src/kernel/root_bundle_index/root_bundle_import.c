#include <kernel/root_bundle_import.h>
#include <kernel/root_bundle_index.h>
#include <kernel/paging.h>
#include <kernel/cpu.h>
#include <kernel/vtd.h>
#include <kernel/log.h>
#include <mm/vmem.h>
#include <utils/memutils.h>

/* BSP 私有 creator owner：take 一次 move 给 mapper，不复制引用、不允许重导入。 */
static struct {
	boot_payload_view_t provider;
	uint64_t resource_id;
	memory_object_t *source;
	root_bundle_plan_t plan;
	bool transferred;
} bootstrap_owner;

static bool provider_valid(const boot_payload_view_t *view,
		const boot_resource_record_t *record) {
	if(!view || !record || !view->physical_start
			|| (view->physical_start & MEM_4KMASK) || !view->byte_length
			|| view->page_count != (view->byte_length + MEM_4KMASK) / MEM_4K
			|| record->released || record->kind != BOOT_RESOURCE_RUNTIME_PAYLOAD
			|| record->reclaim_policy != BOOT_RESOURCE_NEVER_RECLAIM
			|| record->physical_start != view->physical_start
			|| record->page_count != view->page_count) return false;
	if(!paging_physical_range_in_direct_map_window(view->physical_start,
			view->page_count * MEM_4K)) return false;
	pgd_t *pgd = (pgd_t *)vmem_higher_half(g_kernel_pgd_paddr);
	for(size_t i = 0; i < view->page_count; ++i) {
		uintptr_t physical = view->physical_start + i * MEM_4K;
		uintptr_t translated = 0;
		if(paging_translate(pgd, vmem_higher_half(physical), &translated) != 0
				|| translated != physical) return false;
	}
	return true;
}

int root_bundle_take_launch_source(root_bundle_launch_source_t *out) {
	if(!out || !bootstrap_owner.source) return -EINVAL;
	*out = (root_bundle_launch_source_t) {
		.source = bootstrap_owner.source, .plan = bootstrap_owner.plan,
	};
	bootstrap_owner.source = NULL;
	bootstrap_owner.transferred = true;
	/* resource_id 保留：同一次 boot 不能 capture/import 第二个 root。 */
	return 0;
}

int root_bundle_create_segment(const root_bundle_launch_source_t *launch,
		size_t segment_index, memory_object_t **out) {
	if(!launch || !launch->source || !out
			|| segment_index >= launch->plan.segment_count) return -EINVAL;
	const root_bundle_segment_t *s = &launch->plan.segments[segment_index];
	if(!s->mapping_bytes || s->file_bytes > s->memory_bytes
			|| s->memory_bytes > s->mapping_bytes) return -EINVAL;
	uint8_t unused;
	int ret = root_bundle_source_read(launch->source, launch->plan.bundle_bytes,
		0, &unused, 0);
	if(ret != 0) return ret;
	memory_object_t *target = NULL;
	ret = memory_object_create(s->mapping_bytes, &target);
	if(ret != 0) return ret;
	ret = memory_object_commit(target);
	if(ret != 0) goto fail;
	for(size_t offset = 0; offset < s->file_bytes; offset += MEM_4K) {
		size_t chunk = s->file_bytes - offset;
		if(chunk > MEM_4K) chunk = MEM_4K;
		ret = root_bundle_source_read(launch->source, launch->plan.bundle_bytes,
			s->source_offset + offset,
			(void *)vmem_higher_half_from_page(memory_object_page_at(
				target, offset / MEM_4K)), chunk);
		if(ret != 0) goto fail;
	}
	if(s->protection == ROOT_BUNDLE_PROTECTION_RX) {
		ret = memory_object_seal_executable(target);
		if(ret != 0) goto fail;
	}
	*out = target;
	return 0;
fail:
	if(memory_object_destroy(target) != 0) return -EIO;
	return ret;
}

int root_bundle_capture_boot_source(void) {
	if(bootstrap_owner.resource_id || bootstrap_owner.source) return -EBUSY;
	boot_payload_view_t view;
	int ret = boot_env_runtime_payload_view(&view);
	if(ret != 0) return ret;
	const boot_resource_record_t *record = boot_env_resource_find_kind(
		BOOT_RESOURCE_RUNTIME_PAYLOAD);
	if(!provider_valid(&view, record)) return -EINVAL;
	bootstrap_owner.provider = view;
	bootstrap_owner.resource_id = record->resource_id;
	return 0;
}

int root_bundle_source_read(const memory_object_t *source, size_t actual_bytes,
		size_t offset, uint8_t *destination, size_t length) {
	if(!source || !destination || !actual_bytes
			|| actual_bytes > source->size
			|| offset > actual_bytes || length > actual_bytes - offset
			|| !source->committed
			|| source->nr_pages != (actual_bytes + MEM_4KMASK) / MEM_4K)
		return -EINVAL;
	/* 私有 creator 引用使 backing 与 seals 在此只读阶段不再变化。
	 * 先核对全对象，拒绝不能留下部分 destination 写入。 */
	for(size_t i = 0; i < source->nr_pages; ++i)
		if(!memory_object_page_at(source, i)
				|| !(memory_object_seal_at(source, i)
					& MEMORY_SEAL_NO_WRITE))
			return -EPERM;
	while(length) {
		size_t within = offset & MEM_4KMASK;
		size_t chunk = MEM_4K - within;
		if(chunk > length) chunk = length;
		const uint8_t *page = (const uint8_t *)vmem_higher_half_from_page(
			memory_object_page_at(source, offset >> MEM_4KSHIFT));
		memcpy(destination, page + within, chunk);
		destination += chunk;
		offset += chunk;
		length -= chunk;
	}
	return 0;
}

#if defined(ZERO_HOST_TEST) || (defined(EXTERNAL_ROOT) && !defined(QEMU_INTEGRATION_TEST))
static int import_source_transaction(void);
#endif

int root_bundle_import_source(void) {
#if !defined(EXTERNAL_ROOT) || defined(QEMU_INTEGRATION_TEST)
	return -ENOTSUP;
#else
	/* 实际调用点在 CPU 初始化之后、scheduler/AP 启动之前。
	 * 隔离模式要求 VT-d deny-all 已 ACTIVE；未隔离模式按 KARCH-015 登记显式 TCB DMA 路径。
	 * ranked lock 不能在 BUILDING/per_cpu 尚未建立时使用。 */
	if(!per_cpu || !bootstrap_owner.resource_id || bootstrap_owner.source
			|| bootstrap_owner.transferred)
		return -EPERM;
	vtd_runtime_state_t state = vtd_runtime_state();
	bool isolated = state == VTD_RUNTIME_ACTIVE;
	if(state == VTD_RUNTIME_FATAL_STOP
			|| (!isolated && state != VTD_RUNTIME_UNAVAILABLE
				&& state != VTD_RUNTIME_PLAN_READY
				&& state != VTD_RUNTIME_FAILED_PRE_ROOT))
		return -EPERM;
	const boot_resource_record_t *record = boot_env_resource_find(
		bootstrap_owner.resource_id);
	if(!provider_valid(&bootstrap_owner.provider, record)) return -EINVAL;
	#ifndef ZERO_HOST_TEST
	if(isolated)
		printk("isolation: mode=isolated vtd=active root-source=hardware-contains-dma\n");
	else
		printk("isolation: mode=TRUSTED_UNISOLATED root-source=explicit-tcb-dma-path dma=not-contained\n");
	#endif
	return import_source_transaction();
#endif
}

#if defined(ZERO_HOST_TEST) || (defined(EXTERNAL_ROOT) && !defined(QEMU_INTEGRATION_TEST))
static int import_source_transaction(void) {
	const size_t bytes = bootstrap_owner.provider.byte_length;
	const size_t mapping_bytes = bootstrap_owner.provider.page_count * MEM_4K;
	memory_object_t *source = NULL;
	int ret = memory_object_create(mapping_bytes, &source);
	if(ret != 0) return ret;
	ret = memory_object_commit(source);
	if(ret != 0) goto fail;
	for(size_t offset = 0; offset < bytes; offset += MEM_4K) {
		size_t chunk = bytes - offset;
		if(chunk > MEM_4K) chunk = MEM_4K;
		memcpy((void *)vmem_higher_half_from_page(
			memory_object_page_at(source, offset / MEM_4K)),
			(const void *)vmem_higher_half(bootstrap_owner.provider.physical_start
				+ offset), chunk);
	}
	ret = memory_object_seal_range(source, 0, mapping_bytes, MEMORY_SEAL_NO_WRITE);
	if(ret != 0) goto fail;
	root_bundle_plan_t plan;
	uint8_t prefix[ROOT_BUNDLE_INDEX_MAX_BYTES];
	size_t prefix_bytes = bytes < sizeof(prefix) ? bytes : sizeof(prefix);
	ret = root_bundle_source_read(source, bytes, 0, prefix, prefix_bytes);
	if(ret != 0) goto fail;
	if(root_bundle_index_verify(prefix, prefix_bytes,
			bytes, USER_VADDR_MIN, USER_VADDR_MAX, &plan) != ROOT_BUNDLE_INDEX_OK) {
		ret = -EINVAL;
		goto fail;
	}
	bootstrap_owner.plan = plan;
	bootstrap_owner.source = source;
	#ifndef ZERO_HOST_TEST
	printk("root bundle: source verified bytes=%lu pages=%lu segments=%u sealed=NO_WRITE owner=bootstrap external-pending=1\n",
		bytes, source->nr_pages, plan.segment_count);
	#endif
	return 0;
fail:
	/* 未发布、无 mapping 的 object；destroy 结算唯一 creator 引用。
	 * target 后续 deferred reap 释放 backing，不伪称同步 buddy 回基线。 */
	if(memory_object_destroy(source) != 0) return -EIO;
	return ret;
}
#endif

#ifdef ZERO_HOST_TEST
int root_bundle_import_host_test_reset(uintptr_t physical, size_t bytes) {
 if(bootstrap_owner.source) return -EBUSY;
 bootstrap_owner.provider = (boot_payload_view_t){
  .physical_start = physical, .byte_length = bytes,
  .page_count = (bytes + MEM_4KMASK) / MEM_4K};
 bootstrap_owner.resource_id = 1;
 bootstrap_owner.source = NULL;
 bootstrap_owner.transferred = false;
 memset(&bootstrap_owner.plan, 0, sizeof(bootstrap_owner.plan));
 return 0;
}
int root_bundle_import_host_test_run(void) {
 if(bootstrap_owner.source || bootstrap_owner.transferred) return -EPERM;
 return import_source_transaction();
}
memory_object_t *root_bundle_import_host_test_source(void) {
 return bootstrap_owner.source;
}
int root_bundle_import_host_test_release(void) {
 int ret = memory_object_destroy(bootstrap_owner.source);
 if(ret == 0) bootstrap_owner.source = NULL;
 return ret;
}
#endif
