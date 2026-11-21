#include <kernel/resource_grant_mmio.h>

#include <zero/experimental/resource_grant.h>

#include <kernel/address_space.h>
#include <kernel/paging.h>
#include <kernel/panic.h>
#include <kernel/resource_grant.h>
#include <kernel/process.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#endif

#define MMIO_PAGE 4096U

typedef struct resource_grant_mmio_mapping {
	bool active;
	uint32_t slot;
	uint64_t offset;
	uint64_t length;
	uintptr_t target;
	uint64_t protections;
} resource_grant_mmio_mapping_t;

static resource_grant_mmio_mapping_t mappings[RESOURCE_GRANT_MMIO_MAPPING_MAX];

static int map_pages(struct process *process, uintptr_t target, uintptr_t paddr,
		size_t length, bool writable) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(!backend || !backend->map_physical) return -ENOTSUP;
	return backend->map_physical(&process->address_space, target, paddr, length,
		writable);
#else
	size_t done = 0;
	for(; done < length; done += MMIO_PAGE) {
		int ret = paging_map_user_physical_uc_nx_unlocked(
			process->address_space.pgd, target + done, paddr + done, writable);
		if(ret == 0) continue;
		paging_reclaim_batch_t reclaim;
		paging_reclaim_batch_init(&reclaim);
		while(done != 0) {
			done -= MMIO_PAGE;
			int rollback = paging_unmap_unlocked(process->address_space.pgd,
				target + done, &reclaim);
			if(rollback != 0 && rollback != -ENOENT)
				panic("resource grant MMIO: partial map rollback failed");
		}
		paging_reclaim_batch_release(&reclaim);
		return ret;
	}
	return 0;
#endif
}

static int unmap_pages(struct process *process, uintptr_t target, size_t length) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(!backend || !backend->unmap_physical) return -ENOTSUP;
	return backend->unmap_physical(&process->address_space, target, length);
#else
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	int first_error = 0;
	for(size_t offset = 0; offset < length; offset += MMIO_PAGE) {
		int ret = paging_unmap_unlocked(process->address_space.pgd,
			target + offset, &reclaim);
		if(ret != 0 && ret != -ENOENT && first_error == 0) first_error = ret;
	}
	paging_reclaim_batch_release(&reclaim);
	return first_error;
#endif
}

static resource_grant_mmio_mapping_t *find_by_target(uint32_t slot,
		uintptr_t target, uint64_t length) {
	for(uint32_t i = 0; i < RESOURCE_GRANT_MMIO_MAPPING_MAX; i++) {
		resource_grant_mmio_mapping_t *m = &mappings[i];
		if(m->active && m->slot == slot && m->target == target
				&& m->length == length)
			return m;
	}
	return 0;
}

int resource_grant_mmio_shape_ok(uint64_t offset, uint64_t length,
		uintptr_t target, uint64_t protections, uint16_t flags) {
	if(length == 0) return -EINVAL;
	if((offset % MMIO_PAGE) != 0 || (length % MMIO_PAGE) != 0
			|| (target % MMIO_PAGE) != 0)
		return -EINVAL;
	if(flags != ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_MAP_FIXED_NOREPLACE)
		return -EINVAL;
	if(protections == 0
			|| (protections & ~ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_MASK)
			|| !(protections & ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_READ))
		return -EINVAL;
	return 0;
}

int resource_grant_mmio_map(struct process *process, uint32_t slot,
		uint64_t grant_base, uint64_t offset, uint64_t length,
		uintptr_t target, uint64_t protections, uint16_t flags) {
	if(!process) return -EINVAL;
	int shape = resource_grant_mmio_shape_ok(offset, length, target, protections,
		flags);
	if(shape != 0) return shape;
	if(grant_base > UINT64_MAX - offset) return -ERANGE;
	uint64_t paddr = grant_base + offset;
	if(paddr > UINTPTR_MAX || length > UINTPTR_MAX) return -ERANGE;
	if(!address_space_user_range_allowed(target, (size_t)length)) return -EINVAL;
	if(find_by_target(slot, target, length)) return -EEXIST;

	resource_grant_mmio_mapping_t *free_row = 0;
	for(uint32_t i = 0; i < RESOURCE_GRANT_MMIO_MAPPING_MAX; i++) {
		if(!mappings[i].active) { free_row = &mappings[i]; break; }
	}
	if(!free_row) return -ENOSPC;

	/*
	 * 先记账再映射：反过来的话，映射窗口内撤根会看见 leases==0 而放行，
	 * 留下一段已经不属于持有者的物理内存仍然可写。
	 */
	int ret = resource_grant_lease(slot);
	if(ret != 0) return ret;
	bool writable = (protections & ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_WRITE) != 0;
	ret = map_pages(process, target, (uintptr_t)paddr, (size_t)length, writable);
	if(ret != 0) {
		(void)resource_grant_unlease(slot);
		return ret;
	}
	*free_row = (resource_grant_mmio_mapping_t) {
		.active = true, .slot = slot, .offset = offset, .length = length,
		.target = target, .protections = protections,
	};
	return 0;
}

int resource_grant_mmio_unmap(struct process *process, uint32_t slot,
		uintptr_t target, uint64_t length) {
	if(!process || length == 0) return -EINVAL;
	resource_grant_mmio_mapping_t *m = find_by_target(slot, target, length);
	if(!m) return -EINVAL;
	int ret = unmap_pages(process, target, (size_t)length);
	if(ret != 0) return ret;
	*m = (resource_grant_mmio_mapping_t) { 0 };
	(void)resource_grant_unlease(slot);
	return 0;
}

void resource_grant_mmio_release_slot(uint32_t slot) {
	/*
	 * lease 闸门已经让"带活映射的撤销"失败，走到这里说明有残余。
	 * 能做的只有记账复位；真正的拆映射需要 process，而撤销路径不带它。
	 */
	for(uint32_t i = 0; i < RESOURCE_GRANT_MMIO_MAPPING_MAX; i++) {
		if(mappings[i].active && mappings[i].slot == slot) {
			panic("resource grant MMIO: mapping outlived its grant");
		}
	}
}

uint32_t resource_grant_mmio_active(uint32_t slot) {
	uint32_t count = 0;
	for(uint32_t i = 0; i < RESOURCE_GRANT_MMIO_MAPPING_MAX; i++)
		if(mappings[i].active && mappings[i].slot == slot) count++;
	return count;
}
