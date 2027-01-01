#include <kernel/dma_revoke.h>

#include <utils/memutils.h>
#include <zero/errno.h>

static int revoke_fail(dma_revoke_t *revoke, int error) {
	if(revoke->domain) dma_domain_quarantine(revoke->domain);
	if(revoke->object) (void)dma_object_quarantine(revoke->object);
	revoke->state = DMA_REVOKE_QUARANTINED;
	return error != 0 ? error : -EIO;
}

int dma_revoke_init(dma_revoke_t *revoke, dma_domain_t *domain,
		dma_object_t *object, uint64_t owner_generation,
		uint16_t requester_id, uint64_t iova, uint64_t length,
		void *context, const dma_revoke_ops_t *ops) {
	if(!revoke || !domain || !object || !ops)
		return -EINVAL;
	if(!ops->quiesce_driver || !ops->disable_bus_master
			|| !ops->stop_device || !ops->invalidate_iotlb)
		return -EINVAL;
	if(domain->owner_generation != owner_generation
			|| object->owner_generation != owner_generation)
		return -EKEYREVOKED;
	if(dma_domain_state(domain) == DMA_DOMAIN_QUARANTINED)
		return -EPERM;
	if(dma_object_state(object) != DMA_OBJECT_ACTIVE)
		return -EPERM;
	if(dma_object_references(object) != 1)
		return -EBUSY;
	if(!dma_domain_contains(domain, iova, length, object->direction))
		return -ENOENT;

	memset(revoke, 0, sizeof(*revoke));
	revoke->domain = domain;
	revoke->object = object;
	revoke->context = context;
	revoke->owner_generation = owner_generation;
	revoke->requester_id = requester_id;
	revoke->iova = iova;
	revoke->length = length;
	revoke->ops = *ops;
	revoke->state = DMA_REVOKE_IDLE;
	return 0;
}

int dma_revoke_run(dma_revoke_t *revoke) {
	if(!revoke) return -EINVAL;
	if(revoke->state == DMA_REVOKE_QUARANTINED) return -EPERM;
	if(revoke->state != DMA_REVOKE_IDLE) return -EALREADY;

	/* 1. 阻止新 mapping/新 I/O；后续任何失败都不得再开回 ALLOWING。 */
	revoke->state = DMA_REVOKE_STOP_NEW_IO;
	int ret = dma_domain_block(revoke->domain);
	if(ret != 0) return revoke_fail(revoke, ret);

	/* 2. 撤销 driver BAR/执行权并等本地/远端 TLB。 */
	revoke->state = DMA_REVOKE_QUIESCE_DRIVER;
	ret = revoke->ops.quiesce_driver(revoke->context);
	if(ret != 0) return revoke_fail(revoke, ret);

	/* 3. mask interrupt（没有 IRQ 的 profile 可跳过）。 */
	revoke->state = DMA_REVOKE_MASK_INTERRUPT;
	if(revoke->ops.mask_interrupt) {
		ret = revoke->ops.mask_interrupt(revoke->context);
		if(ret != 0) return revoke_fail(revoke, ret);
	}

	/* 4. 关闭并 readback bus master；证明不了就不能继续拆映射。 */
	revoke->state = DMA_REVOKE_DISABLE_BUS_MASTER;
	ret = revoke->ops.disable_bus_master(revoke->context);
	if(ret != 0) return revoke_fail(revoke, ret);

	/* 5. 停止/复位设备并确认 idle。 */
	revoke->state = DMA_REVOKE_STOP_DEVICE;
	ret = revoke->ops.stop_device(revoke->context);
	if(ret != 0) return revoke_fail(revoke, ret);

	/* 6. 只在 blocked domain 上 detach requester。 */
	revoke->state = DMA_REVOKE_DETACH_REQUESTER;
	ret = dma_domain_detach(revoke->domain, revoke->requester_id,
		revoke->owner_generation);
	if(ret != 0) return revoke_fail(revoke, ret);

	/* 7. requester 已 detach 后等 IOTLB completion。 */
	revoke->state = DMA_REVOKE_INVALIDATE_IOTLB;
	ret = revoke->ops.invalidate_iotlb(revoke->context);
	if(ret != 0) return revoke_fail(revoke, ret);

	/* 8. IOTLB 完成后才 unmap IOVA。 */
	revoke->state = DMA_REVOKE_UNMAP;
	ret = dma_domain_unmap(revoke->domain, revoke->iova, revoke->length);
	if(ret != 0) return revoke_fail(revoke, ret);

	/* 9. 最后按引用计数 unpin；失败/仍有引用时保留终态而不是发布 RELEASED。 */
	revoke->state = DMA_REVOKE_UNPIN;
	ret = dma_object_release(revoke->object);
	if(ret != 0) return revoke_fail(revoke, ret);
	if(dma_object_state(revoke->object) != DMA_OBJECT_RELEASED
			|| dma_object_references(revoke->object) != 0
			|| dma_object_pinned_pages(revoke->object) != 0)
		return revoke_fail(revoke, -EBUSY);

	revoke->state = DMA_REVOKE_RELEASED;
	return 0;
}

dma_revoke_state_t dma_revoke_state(const dma_revoke_t *revoke) {
	return revoke ? revoke->state : DMA_REVOKE_QUARANTINED;
}

static int domain_revoke_fail(dma_domain_revoke_t *revoke, int error) {
	if(revoke->domain) dma_domain_quarantine(revoke->domain);
	for(size_t i = 0; i < revoke->count; ++i)
		if(revoke->entries[i].object)
			(void)dma_object_quarantine(revoke->entries[i].object);
	revoke->state = DMA_REVOKE_QUARANTINED;
	return error != 0 ? error : -EIO;
}

static int domain_ops_valid(const dma_revoke_ops_t *ops) {
	return ops && ops->quiesce_driver && ops->disable_bus_master
		&& ops->stop_device && ops->invalidate_iotlb;
}

int dma_domain_revoke_init(dma_domain_revoke_t *revoke,
		dma_domain_t *domain, const dma_revoke_entry_t *entries,
		size_t count, uint64_t owner_generation, uint16_t requester_id,
		void *context, const dma_revoke_ops_t *ops) {
	if(!revoke || !domain || !entries || count == 0 || !domain_ops_valid(ops))
		return -EINVAL;
	if(count > DMA_DOMAIN_REVOKE_MAX_ENTRIES) return -E2BIG;
	if(domain->owner_generation != owner_generation) return -EKEYREVOKED;
	if(dma_domain_state(domain) == DMA_DOMAIN_QUARANTINED) return -EPERM;
	uint32_t mapping_count = dma_iova_mapping_count(&domain->iova);
	if(mapping_count > count) return -EBUSY;
	if(mapping_count < count) return -ENOENT;

	bool matched[DMA_IOVA_MAX_MAPPINGS] = { false };
	for(size_t i = 0; i < count; ++i) {
		dma_object_t *object = entries[i].object;
		if(!object || entries[i].length == 0) return -EINVAL;
		if(object->owner_generation != owner_generation)
			return -EKEYREVOKED;
		if(dma_object_state(object) != DMA_OBJECT_ACTIVE) return -EPERM;
		if(dma_object_references(object) != 1) return -EBUSY;
		if(entries[i].length != object->length) return -EINVAL;
		for(size_t prev = 0; prev < i; ++prev)
			if(entries[prev].object == object) return -EINVAL;
		uint32_t match = UINT32_MAX;
		for(uint32_t m = 0; m < mapping_count; ++m) {
			const dma_iova_mapping_t *mapping = &domain->iova.mappings[m];
			if(mapping->iova == entries[i].iova
					&& mapping->length == entries[i].length
					&& mapping->owner_generation == owner_generation) {
				match = m;
				break;
			}
		}
		if(match == UINT32_MAX) return -ENOENT;
		if(matched[match]) return -EINVAL;
		if(!dma_domain_contains(domain, entries[i].iova,
				entries[i].length, object->direction))
			return -ENOENT;
		matched[match] = true;
	}

	memset(revoke, 0, sizeof(*revoke));
	revoke->domain = domain;
	revoke->context = context;
	revoke->owner_generation = owner_generation;
	revoke->requester_id = requester_id;
	revoke->count = count;
	revoke->ops = *ops;
	for(size_t i = 0; i < count; ++i) revoke->entries[i] = entries[i];
	revoke->state = DMA_REVOKE_IDLE;
	return 0;
}

int dma_domain_revoke_run(dma_domain_revoke_t *revoke) {
	if(!revoke) return -EINVAL;
	if(revoke->state == DMA_REVOKE_QUARANTINED) return -EPERM;
	if(revoke->state != DMA_REVOKE_IDLE) return -EALREADY;

	revoke->state = DMA_REVOKE_STOP_NEW_IO;
	int ret = dma_domain_block(revoke->domain);
	if(ret != 0) return domain_revoke_fail(revoke, ret);

	revoke->state = DMA_REVOKE_QUIESCE_DRIVER;
	ret = revoke->ops.quiesce_driver(revoke->context);
	if(ret != 0) return domain_revoke_fail(revoke, ret);

	revoke->state = DMA_REVOKE_MASK_INTERRUPT;
	if(revoke->ops.mask_interrupt) {
		ret = revoke->ops.mask_interrupt(revoke->context);
		if(ret != 0) return domain_revoke_fail(revoke, ret);
	}

	revoke->state = DMA_REVOKE_DISABLE_BUS_MASTER;
	ret = revoke->ops.disable_bus_master(revoke->context);
	if(ret != 0) return domain_revoke_fail(revoke, ret);

	revoke->state = DMA_REVOKE_STOP_DEVICE;
	ret = revoke->ops.stop_device(revoke->context);
	if(ret != 0) return domain_revoke_fail(revoke, ret);

	revoke->state = DMA_REVOKE_DETACH_REQUESTER;
	ret = dma_domain_detach(revoke->domain, revoke->requester_id,
		revoke->owner_generation);
	if(ret != 0) return domain_revoke_fail(revoke, ret);

	revoke->state = DMA_REVOKE_INVALIDATE_IOTLB;
	ret = revoke->ops.invalidate_iotlb(revoke->context);
	if(ret != 0) return domain_revoke_fail(revoke, ret);

	revoke->state = DMA_REVOKE_UNMAP;
	for(size_t i = 0; i < revoke->count; ++i) {
		ret = dma_domain_unmap(revoke->domain, revoke->entries[i].iova,
			revoke->entries[i].length);
		if(ret != 0) return domain_revoke_fail(revoke, ret);
	}

	revoke->state = DMA_REVOKE_UNPIN;
	for(size_t i = 0; i < revoke->count; ++i) {
		dma_object_t *object = revoke->entries[i].object;
		ret = dma_object_release(object);
		if(ret != 0) return domain_revoke_fail(revoke, ret);
		if(dma_object_state(object) != DMA_OBJECT_RELEASED
				|| dma_object_references(object) != 0
				|| dma_object_pinned_pages(object) != 0)
			return domain_revoke_fail(revoke, -EBUSY);
	}
	if(dma_iova_mapping_count(&revoke->domain->iova) != 0)
		return domain_revoke_fail(revoke, -EBUSY);

	revoke->state = DMA_REVOKE_RELEASED;
	return 0;
}

dma_revoke_state_t dma_domain_revoke_state(
		const dma_domain_revoke_t *revoke) {
	return revoke ? revoke->state : DMA_REVOKE_QUARANTINED;
}
