#include <kernel/device_claim_authority.h>
#include <kernel/device_claim_profile_backend.h>
#include <kernel/device_irq_route.h>
#include <kernel/user_copy.h>
#include <kernel/external_vector.h>
#include <kernel/intr.h>
#include <kernel/clocksource.h>
#include <kernel/pio_lease.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

static device_claim_authority_t claim_pool[DEVICE_CLAIM_MAX_TRANSACTIONS];
static device_claim_control_object_t control_pool[DEVICE_CLAIM_MAX_TRANSACTIONS];
static device_claim_bundle_object_t bundle_pool[DEVICE_CLAIM_MAX_TRANSACTIONS];
static device_claim_mmio_resource_object_t mmio_pool[DEVICE_CLAIM_MAX_TRANSACTIONS * 2U];
static device_claim_pio_resource_object_t pio_pool[
	DEVICE_CLAIM_MAX_TRANSACTIONS * DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
static device_claim_irq_resource_object_t irq_pool[DEVICE_CLAIM_MAX_TRANSACTIONS];
static volatile uint32_t claim_used[DEVICE_CLAIM_MAX_TRANSACTIONS];
static volatile uint32_t control_used[DEVICE_CLAIM_MAX_TRANSACTIONS];
static volatile uint32_t bundle_used[DEVICE_CLAIM_MAX_TRANSACTIONS];
static volatile uint32_t mmio_used[DEVICE_CLAIM_MAX_TRANSACTIONS * 2U];
static volatile uint32_t pio_used[
	DEVICE_CLAIM_MAX_TRANSACTIONS * DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
static volatile uint32_t irq_used[DEVICE_CLAIM_MAX_TRANSACTIONS];

static irq_flags_t authority_irq_lock(irq_spinlock_t *lock);
static void authority_irq_unlock(irq_spinlock_t *lock, irq_flags_t flags);

struct intr_regs_frame *claim_irq_dispatch(struct intr_regs_frame *frame,
		void *data) {
	device_claim_irq_resource_object_t *irq = data;
	if(device_irq_mask(irq->vector, claim_irq_dispatch, irq) != 0) {
		device_claim_authority_fault(irq->claim, 5);
		return frame;
	}
	irq_flags_t irq_flags = authority_irq_lock(&irq->lock);
	bool wake_waiter = false;
	if((irq->state == 1 || irq->state == 4 || irq->state == 6)
			&& (irq->state == 6 || !irq->outstanding)) {
		irq->state = 2;
		irq->outstanding = true;
		irq->delivery_sequence++;
		irq->delivery_identity = (zero_experimental_device_identity_t) {
			.low = irq->resource.resource_epoch,
			.high = irq->delivery_sequence,
		};
		(void)clocksource_ns_checked(&irq->delivery_timestamp_ns);
		wake_waiter = true;
	}
	authority_irq_unlock(&irq->lock, irq_flags);
	if(wake_waiter)
		device_claim_irq_wake_waiter(irq, WAIT_RESULT_CONDITION);
	return frame;
}
static irq_spinlock_t reap_lock;
static list_node_t reap_queue;
static bool reap_queue_initialized;

static irq_flags_t authority_irq_lock(irq_spinlock_t *lock) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(lock);
	return 0;
#else
	return irq_spinlock_acquire(lock);
#endif
}

static void authority_irq_unlock(irq_spinlock_t *lock, irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(lock);
#else
	irq_spinlock_release(lock, flags);
#endif
}

static void queue_reap(device_claim_authority_t *claim) {
	irq_flags_t flags = authority_irq_lock(&reap_lock);
	if(!reap_queue_initialized) {
		list_init(&reap_queue);
		reap_queue_initialized = true;
	}
	if(!claim->reap_queued && kobject_try_get(&claim->object)) {
		claim->reap_queued = true;
		list_append(&reap_queue, &claim->reap_node);
	}
	authority_irq_unlock(&reap_lock, flags);
}

static int catalog_register(device_claim_authority_t *claim) {
	device_discovery_catalog_object_t *catalog = claim->transaction->catalog;
	irq_flags_t flags = device_claim_lock_acquire();
	int ret = catalog->claims_live ? -ENOSPC : -EOBJCLOSED;
	bool singleton = claim->private_binding.flags
		& DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON;
	for(uint32_t i = 0; singleton && catalog->claims_live
			&& i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++) {
		device_claim_authority_t *existing = catalog->committed_claims[i];
		if(existing && existing->private_binding.flags
				& DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON
				&& device_discovery_locator_equal(&existing->device_locator,
					&claim->device_locator)
				&& existing->device_incarnation == claim->device_incarnation
				&& existing->private_binding.group_generation
					== claim->private_binding.group_generation) {
			ret = -EBUSY;
			singleton = false;
		}
	}
	if(ret == -EBUSY) {
		device_claim_lock_release(flags);
		return ret;
	}
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(catalog->claims_live && !catalog->committed_claims[i]) {
			if(!kobject_try_get(&claim->object)) { ret = -EOBJCLOSED; break; }
			atomic_store(&claim->publication_gate, 1, ATOMIC_RELEASE);
			catalog->committed_claims[i] = claim;
			claim->catalog_registered = true;
			ret = 0;
			break;
		}
	device_claim_lock_release(flags);
	return ret;
}

static void catalog_unregister(device_claim_authority_t *claim) {
	if(!claim->catalog_registered) return;
	device_discovery_catalog_object_t *catalog = claim->transaction->catalog;
	bool drop = false;
	irq_flags_t flags = device_claim_lock_acquire();
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(catalog->committed_claims[i] == claim) {
			catalog->committed_claims[i] = NULL;
			drop = true;
			break;
		}
	claim->catalog_registered = false;
	device_claim_lock_release(flags);
	if(drop) kobject_put(&claim->object);
}

static void *pool_take(void *pool, size_t stride, volatile uint32_t *used,
		size_t capacity, uint8_t *out_slot) {
	for(uint8_t i = 0; i < capacity; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&used[i], &expected, 1,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		void *entry = (uint8_t *)pool + i * stride;
		memset(entry, 0, stride);
		*out_slot = i;
		return entry;
	}
	return NULL;
}

static void pool_release(volatile uint32_t *used, uint8_t slot,
		size_t capacity) {
	uint32_t expected = 1;
	if(slot >= capacity
			|| !atomic_compare_exchange_strong(&used[slot], &expected, 0,
				ATOMIC_RELEASE, ATOMIC_RELAXED))
		panic("device claim authority: pool release mismatch");
}

static bool lease_retain(void *context) {
	device_claim_mmio_lease_t *slot = context;
	return kobject_try_get(&slot->owner->object);
}

static void lease_release(void *context) {
	device_claim_mmio_lease_t *slot = context;
	kobject_put(&slot->owner->object);
}

static int lease_revoke(void *context,
		const physical_resource_publication_t *pending) {
	(void)pending;
	device_claim_mmio_lease_t *slot = context;
	return device_claim_authority_revoke(slot->owner, 1);
}

bool device_claim_authority_mmio_leases_pinned(device_claim_authority_t *claim) {
	if(!claim) return false;
	for(uint16_t i = 0; i < claim->mmio_lease_count; i++)
		if(claim->mmio_leases[i].lease.active
				&& claim->mmio_leases[i].lease.pins != 0)
			return true;
	return false;
}

void device_claim_authority_mmio_lease_unpin(device_claim_authority_t *claim) {
	if(!claim) return;
	for(uint16_t i = 0; i < claim->mmio_lease_count; i++)
		if(claim->mmio_leases[i].lease.active)
			physical_resource_registry_lease_unpin(&claim->mmio_leases[i].lease);
}

static lifetime_death_result_t owner_died(kobject_t *subscriber,
		void *context) {
	(void)context;
	device_claim_authority_t *claim = container_of(subscriber,
		device_claim_authority_t, object);
	device_claim_authority_fault(claim, 6);
	return LIFETIME_DEATH_CLEANUP_DEBT;
}

static void claim_release(kobject_t *base) {
	device_claim_authority_t *claim = container_of(base,
		device_claim_authority_t, object);
	for(uint16_t i = 0; i < claim->mmio_lease_count; i++)
		if(claim->mmio_leases[i].lease.active)
			physical_resource_registry_lease_release(
				&claim->mmio_leases[i].lease);
	lifetime_subscription_unbind(&claim->owner_subscription);
	device_claim_transaction_put(claim->transaction);
	pool_release(claim_used, claim->pool_slot, DEVICE_CLAIM_MAX_TRANSACTIONS);
}

static void control_release(kobject_t *base) {
	device_claim_control_object_t *control = container_of(base,
		device_claim_control_object_t, object);
	device_claim_authority_t *claim = control->claim;
	if(claim->published) (void)device_claim_authority_revoke(claim, 2);
	kobject_put(&claim->object);
	pool_release(control_used, control->pool_slot, DEVICE_CLAIM_MAX_TRANSACTIONS);
}

static void bundle_release(kobject_t *base) {
	device_claim_bundle_object_t *bundle = container_of(base,
		device_claim_bundle_object_t, object);
	kobject_put(&bundle->claim->object);
	pool_release(bundle_used, bundle->pool_slot, DEVICE_CLAIM_MAX_TRANSACTIONS);
}

static void mmio_release(kobject_t *base) {
	device_claim_mmio_resource_object_t *resource = container_of(base,
		device_claim_mmio_resource_object_t, object);
	kobject_put(&resource->claim->object);
	pool_release(mmio_used, resource->pool_slot, DEVICE_CLAIM_MAX_TRANSACTIONS * 2U);
}

static void pio_release(kobject_t *base) {
	device_claim_pio_resource_object_t *resource = container_of(base,
		device_claim_pio_resource_object_t, object);
	kobject_put(&resource->claim->object);
	pool_release(pio_used, resource->pool_slot,
		DEVICE_CLAIM_MAX_TRANSACTIONS * DEVICE_CLAIM_PROFILE_MAX_RESOURCES);
}

static void irq_release(kobject_t *base) {
	device_claim_irq_resource_object_t *resource = container_of(base,
		device_claim_irq_resource_object_t, object);
	if(resource->registered || resource->vector_allocated)
		panic("device claim authority: releasing live IRQ resource");
	kobject_put(&resource->claim->object);
	pool_release(irq_used, resource->pool_slot, DEVICE_CLAIM_MAX_TRANSACTIONS);
}

int device_claim_authority_stage(device_claim_transaction_t *transaction,
		process_t *target, const device_claim_profile_backend_t *backend,
		const zero_experimental_device_identity_t *claim_identity,
		device_claim_staged_resources_t *out_resources) {
	if(!transaction || !target || !backend || !claim_identity || !out_resources
			|| transaction->manifest.resource_count == 0
			|| transaction->manifest.resource_count
				> DEVICE_CLAIM_PROFILE_MAX_RESOURCES)
		return -EINVAL;
	memset(out_resources, 0, sizeof(*out_resources));
	uint8_t claim_slot;
	device_claim_authority_t *claim = pool_take(claim_pool, sizeof(*claim),
		claim_used, DEVICE_CLAIM_MAX_TRANSACTIONS, &claim_slot);
	if(!claim) return -ENOSPC;
	claim->pool_slot = claim_slot;
	claim->state = DEVICE_CLAIM_AUTHORITY_STAGED;
	list_init(&claim->mappings);
	list_init(&claim->reap_node);
	claim->transaction = transaction;
	claim->backend = backend;
	claim->claim_identity = *claim_identity;
	claim->device_identity = transaction->manifest.device_identity;
	claim->device_locator = transaction->manifest.device_locator;
	claim->class_identity = transaction->manifest.class_identity;
	claim->device_generation = transaction->manifest.device_generation;
	claim->device_incarnation = transaction->manifest.device_incarnation;
	claim->topology_generation = transaction->manifest.topology_generation;
	claim->private_binding = transaction->manifest.private_binding;
	device_claim_transaction_get(transaction);
	lifetime_subscription_init(&claim->owner_subscription);
	if(!transaction->target_process) {
		device_claim_transaction_put(transaction);
		pool_release(claim_used, claim_slot, DEVICE_CLAIM_MAX_TRANSACTIONS);
		return -EOBJCLOSED;
	}
	claim->owner_identity = transaction->target_process_identity;
	kobject_init(&claim->object, KOBJECT_TYPE_DEVICE_CLAIM_CONTROL, claim_release);
	int bind = lifetime_anchor_bind(&target->lifetime_anchor,
		&claim->owner_subscription, &claim->object, owner_died, NULL);
	if(bind != 0) {
		kobject_put(&claim->object);
		return bind;
	}
	uint8_t control_slot;
	device_claim_control_object_t *control = pool_take(control_pool,
		sizeof(*control), control_used, DEVICE_CLAIM_MAX_TRANSACTIONS,
		&control_slot);
	uint8_t bundle_slot;
	device_claim_bundle_object_t *bundle = control ? pool_take(bundle_pool,
		sizeof(*bundle), bundle_used, DEVICE_CLAIM_MAX_TRANSACTIONS,
		&bundle_slot) : NULL;
	uint8_t irq_slot = 0;
	uint8_t mmio_slots[DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	device_claim_mmio_resource_object_t *mmios[
		DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	uint16_t mmio_count = 0;
	uint8_t pio_slots[DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	device_claim_pio_resource_object_t *pios[
		DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	uint16_t pio_count = 0;
	device_claim_irq_resource_object_t *irq = NULL;
	bool resources_valid = bundle != NULL;
	for(uint16_t i = 0; resources_valid
			&& i < transaction->manifest.resource_count; i++) {
		uint16_t type = transaction->manifest.resources[i].resource.resource_type;
		if(type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO
				&& mmio_count < DEVICE_CLAIM_PROFILE_MAX_RESOURCES) {
			mmios[mmio_count] = pool_take(mmio_pool, sizeof(*mmios[0]),
				mmio_used, DEVICE_CLAIM_MAX_TRANSACTIONS * 2U,
				&mmio_slots[mmio_count]);
			if(!mmios[mmio_count]) resources_valid = false;
			else mmio_count++;
		} else if(type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO
				&& pio_count < DEVICE_CLAIM_PROFILE_MAX_RESOURCES) {
			pios[pio_count] = pool_take(pio_pool, sizeof(*pios[0]),
				pio_used,
				DEVICE_CLAIM_MAX_TRANSACTIONS
					* DEVICE_CLAIM_PROFILE_MAX_RESOURCES,
				&pio_slots[pio_count]);
			if(!pios[pio_count]) resources_valid = false;
			else pio_count++;
		} else if(type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ && !irq)
			irq = pool_take(irq_pool, sizeof(*irq), irq_used,
				DEVICE_CLAIM_MAX_TRANSACTIONS, &irq_slot);
		else resources_valid = false;
		if(type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ && !irq)
			resources_valid = false;
	}
	if(!control || !bundle || !resources_valid) {
		if(control) pool_release(control_used, control_slot,
			DEVICE_CLAIM_MAX_TRANSACTIONS);
		if(bundle) pool_release(bundle_used, bundle_slot,
			DEVICE_CLAIM_MAX_TRANSACTIONS);
		for(uint16_t i = 0; i < mmio_count; i++)
			if(mmios[i]) pool_release(mmio_used, mmio_slots[i],
				DEVICE_CLAIM_MAX_TRANSACTIONS * 2U);
		for(uint16_t i = 0; i < pio_count; i++)
			if(pios[i]) pool_release(pio_used, pio_slots[i],
				DEVICE_CLAIM_MAX_TRANSACTIONS
					* DEVICE_CLAIM_PROFILE_MAX_RESOURCES);
		if(irq) pool_release(irq_used, irq_slot,
			DEVICE_CLAIM_MAX_TRANSACTIONS);
		kobject_put(&claim->object);
		return -ENOTSUP;
	}
	out_resources->mmio_count = mmio_count;
	out_resources->pio_count = pio_count;
	control->pool_slot = control_slot;
	control->claim = claim;
	kobject_init(&control->object, KOBJECT_TYPE_DEVICE_CLAIM_CONTROL,
		control_release);
	kobject_try_get(&claim->object);
	bundle->pool_slot = bundle_slot;
	bundle->claim = claim;
	kobject_init(&bundle->object, KOBJECT_TYPE_DEVICE_RESOURCE_BUNDLE,
		bundle_release);
	kobject_try_get(&claim->object);
	uint16_t mmio_index = 0;
	uint16_t pio_index = 0;
	for(uint16_t i = 0; i < transaction->manifest.resource_count; i++) {
		device_claim_manifest_resource_t *source
			= &transaction->manifest.resources[i];
		if(source->resource.resource_type
				== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO) {
			device_claim_mmio_resource_object_t *mmio
				= mmios[mmio_index];
			mmio->pool_slot = mmio_slots[mmio_index];
			mmio->claim = claim;
			mmio->lease_slot = -1;
			mmio->resource = source->resource;
			mmio->detail = source->detail.mmio;
			kobject_init(&mmio->object, KOBJECT_TYPE_DEVICE_CLAIM_MMIO_RESOURCE,
				mmio_release);
			kobject_try_get(&claim->object);
			out_resources->objects[i] = &mmio->object;
			out_resources->mmios[mmio_index] = mmio;
			if(mmio_index == 0) out_resources->mmio = mmio;
			mmio_index++;
		} else if(source->resource.resource_type
				== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO) {
			device_claim_pio_resource_object_t *pio = pios[pio_index];
			pio->pool_slot = pio_slots[pio_index];
			pio->claim = claim;
			pio->resource = source->resource;
			pio->detail = source->detail.pio;
			kobject_init(&pio->object, KOBJECT_TYPE_DEVICE_CLAIM_PIO_RESOURCE,
				pio_release);
			kobject_try_get(&claim->object);
			out_resources->objects[i] = &pio->object;
			out_resources->pios[pio_index] = pio;
			if(pio_index == 0) out_resources->pio = pio;
			pio_index++;
		} else {
			irq->pool_slot = irq_slot;
			irq->claim = claim;
			irq->resource = source->resource;
			irq->detail = source->detail.irq;
			kobject_init(&irq->object, KOBJECT_TYPE_DEVICE_CLAIM_IRQ_RESOURCE,
				irq_release);
			kobject_try_get(&claim->object);
			out_resources->objects[i] = &irq->object;
			out_resources->irq = irq;
			claim->irq_resource = irq;
			if(!kobject_try_get(&irq->object))
				panic("device claim authority: failed to retain IRQ cleanup reference");
		}
	}
	out_resources->control = control;
	out_resources->bundle = bundle;
	kobject_put(&claim->object);
	return 0;
}

#ifndef ZERO_HOST_TEST
/*
 * 判断 aperture 与 bootstrap direct-map 窗口的关系。窗口内页必须先移除
 * alias 才能登记为 userspace MMIO authority；窗口外本来没有 alias，直接按
 * 无隔离标志登记。跨窗口边界的 aperture 需要拆分登记语义，本纪元不猜，
 * 直接 fail closed。flags 必须与后续 lease 请求完全一致。
 */
typedef enum {
	MMIO_ALIAS_NONE,
	MMIO_ALIAS_FULL,
	MMIO_ALIAS_PARTIAL,
} mmio_alias_t;

static mmio_alias_t mmio_range_direct_map_alias(uint64_t base,
		uint64_t length) {
	uint64_t inside = 0;
	for(uint64_t offset = 0; offset < length; offset += MEM_4K)
		if(paging_physical_range_in_direct_map_window(
				(uintptr_t)(base + offset), MEM_4K))
			inside++;
	uint64_t pages = length / MEM_4K;
	if(inside == 0) return MMIO_ALIAS_NONE;
	return inside == pages ? MMIO_ALIAS_FULL : MMIO_ALIAS_PARTIAL;
}

/*
 * Kernel 是 BAR 长度的 authority，因此 MMIO 物理范围的 publication 也在
 * Kernel 侧、按自己的 PCI fact 派生结果建立；userspace 只提交 claim 请求，
 * 不能自证某段物理范围属于某设备。
 *
 * 顺序有意固定：若 aperture 落在 bootstrap direct-map 窗口内，先逐页移除
 * alias，再登记 `DIRECT_MAP_QUARANTINED` publication；否则按无隔离标志登记。
 * alias 一旦移除不可恢复，所以任何一步失败都 fail closed，不尝试回滚成
 * “仍可直写”。返回的 flags 必须原样用于随后的 lease，否则 registry 找不到
 * 对应 publication。
 */
static int publish_mmio_range(device_claim_authority_t *claim,
		device_claim_mmio_resource_object_t *mmio, uint32_t *out_flags) {
	uint64_t base = mmio->detail.physical_base;
	uint64_t length = mmio->detail.length;
	uint64_t granularity = mmio->detail.page_granularity;
	if(length == 0 || granularity == 0 || (granularity & (granularity - 1))
			|| base > UINT64_MAX - (length - 1)
			|| (base & (granularity - 1)))
		return -EINVAL;
	if((length & (granularity - 1))
			|| !paging_phys_addr_valid(base)
			|| !paging_phys_addr_valid(base + length - 1))
		return -EINVAL;
	mmio_alias_t alias = mmio_range_direct_map_alias(base, length);
	if(alias == MMIO_ALIAS_PARTIAL) return -ENOTSUP;
	if(alias == MMIO_ALIAS_FULL) {
		int ret = paging_direct_map_quarantine_mmio((uintptr_t)base,
			(size_t)length);
		if(ret != 0) return ret;
	}
	uint32_t flags = alias == MMIO_ALIAS_FULL
		? PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED : 0;
	physical_resource_publication_t publication = {
		.device_generation = claim->device_generation,
		.resource_identity = mmio->resource.resource_key,
		.physical_base = base,
		.length = length,
		.page_granularity = granularity,
		.cache_policy = mmio->detail.cache_policy,
		.flags = flags,
	};
	void *identity = publication.device_identity.bytes;
	memcpy(identity, &claim->device_identity.low, sizeof(uint64_t));
	memcpy((uint8_t *)identity + sizeof(uint64_t), &claim->device_identity.high,
		sizeof(uint64_t));
	int ret = physical_resource_registry_publish(&publication);
	if(ret == 0) {
		*out_flags = flags;
		return 0;
	}
	/*
	 * 同一 device generation 上重复 claim 同一 aperture 是合法的：publication
	 * 已存在且内容一致，registry 以 `-ESTALE` 拒绝“不递增 generation 的重复
	 * 发布”。这里用只读 claim 做精确比对（含 flags/长度/粒度）后按幂等成功
	 * 处理；内容不一致仍然失败，不让调用者把一个旧 publication 当成自己的。
	 */
	if(ret != -ESTALE) return ret;
	physical_resource_mmio_request_t request = {
		.resource_identity = mmio->resource.resource_key,
		.physical_base = base,
		.length = length,
		.page_granularity = granularity,
		.cache_policy = mmio->detail.cache_policy,
		.flags = flags,
	};
	physical_resource_claim_t existing;
	ret = physical_resource_registry_claim_mmio(&publication.device_identity,
		publication.device_generation, &request, &existing);
	if(ret != 0) return ret;
	*out_flags = flags;
	return 0;
}

#endif /* !ZERO_HOST_TEST */

int device_claim_authority_prepare_mmio(device_claim_authority_t *claim,
		device_claim_mmio_resource_object_t *mmio) {
	if(!claim || !mmio || mmio->claim != claim
			|| atomic_load(&claim->state, ATOMIC_ACQUIRE)
				!= DEVICE_CLAIM_AUTHORITY_STAGED)
		return -EINVAL;
	if(mmio->lease_slot >= 0 || claim->mmio_lease_count
			>= DEVICE_CLAIM_PROFILE_MAX_RESOURCES)
		return -EINVAL;
	uint32_t flags = PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED;
#ifdef ZERO_HOST_TEST
	/* host 侧没有真实页表；fixture 自己登记 TEST_ONLY publication。 */
	flags = PHYSICAL_RESOURCE_FLAG_TEST_ONLY
		| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE;
#else
	int published = publish_mmio_range(claim, mmio, &flags);
	if(published != 0) return published;
#endif
	device_claim_mmio_lease_t *slot
		= &claim->mmio_leases[claim->mmio_lease_count];
	slot->owner = claim;
	int ret = physical_resource_registry_claim_mmio_range_subscribe_pinned(
		mmio->detail.physical_base, mmio->detail.length,
		mmio->detail.page_granularity, mmio->detail.cache_policy,
		flags,
		&slot->lease, lease_retain, lease_release, lease_revoke,
		slot, &slot->claim);
	if(ret == 0) {
		mmio->lease_slot = (int16_t)claim->mmio_lease_count;
		claim->mmio_lease_count++;
	}
	return ret;
}

int device_claim_authority_prepare_isa_irq(device_claim_authority_t *claim,
		device_claim_irq_resource_object_t *irq, uint8_t isa_irq) {
	if(!claim || !irq || irq->claim != claim || claim->irq_resource != irq)
		return -EINVAL;
	/*
	 * 路由按设备自己的 evidence 走：trigger/polarity 来自该资源的记录，
	 * 不由 backend 或总线默认值决定。MADT 只提供 GSI 映射。
	 */
	int ret = device_irq_route_isa_typed(isa_irq,
		irq->detail.trigger, irq->detail.polarity,
		&irq->ctrl_data, &irq->gsi);
	if(ret == 0 && irq->gsi != irq->detail.source) ret = -EPERM;
	if(ret == 0) ret = external_vector_allocate(&irq->vector);
	if(ret == 0) irq->vector_allocated = true;
	if(ret == 0) ret = device_irq_register_masked(irq->vector,
		claim_irq_dispatch, irq, irq->ctrl_data);
	if(ret == 0) irq->registered = true;
	if(ret != 0 && irq->vector_allocated) {
		int release = external_vector_cancel(irq->vector);
		if(release == 0 || release == -ENOENT) irq->vector_allocated = false;
		else ret = release;
	}
	return ret;
}

bool device_claim_authority_publish(device_claim_authority_t *claim,
		uint64_t committed_timestamp_ns) {
	uint32_t expected = DEVICE_CLAIM_AUTHORITY_STAGED;
	if(!atomic_compare_exchange_strong(&claim->state, &expected,
			DEVICE_CLAIM_AUTHORITY_ACTIVE, ATOMIC_RELEASE, ATOMIC_ACQUIRE))
		panic("device claim authority: revoked staged claim published");
	claim->published = true;
	uint32_t gate = atomic_load(&claim->publication_gate, ATOMIC_ACQUIRE);
	while((gate == 1 || gate == 2)
			&& !atomic_compare_exchange_weak(&claim->publication_gate, &gate, 3,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {}
	if(gate != 1 && gate != 2)
		panic("device claim authority: invalid publication gate");
	bool pending = gate == 2;
	device_claim_transaction_publish_committed(claim->transaction,
		committed_timestamp_ns);
	return pending;
}

int device_claim_authority_catalog_reserve(device_claim_authority_t *claim) {
	if(!claim || claim->catalog_registered) return -EINVAL;
	return catalog_register(claim);
}

void device_claim_authority_abort(device_claim_authority_t *claim) {
	if(!claim) return;
	atomic_store(&claim->publication_gate, 0, ATOMIC_RELEASE);
	(void)device_claim_authority_revoke(claim, 4);
}

int device_claim_authority_revoke(device_claim_authority_t *claim,
		uint32_t reason) {
	if(!claim || reason == 0) return -EINVAL;
	uint32_t state = atomic_load(&claim->state, ATOMIC_ACQUIRE);
	while(state == DEVICE_CLAIM_AUTHORITY_STAGED
			|| state == DEVICE_CLAIM_AUTHORITY_ACTIVE) {
		if(atomic_compare_exchange_weak(&claim->state, &state,
				DEVICE_CLAIM_AUTHORITY_REVOKING, ATOMIC_ACQ_REL,
				ATOMIC_ACQUIRE)) {
			device_claim_transaction_publish_revoking(claim->transaction);
			device_claim_transaction_flush_state(claim->transaction);
			break;
		}
	}
	if(atomic_load(&claim->state, ATOMIC_ACQUIRE)
			== DEVICE_CLAIM_AUTHORITY_REVOKING) {
		device_claim_transaction_publish_revoking(claim->transaction);
		device_claim_transaction_flush_state(claim->transaction);
	}
	if(state == DEVICE_CLAIM_AUTHORITY_RELEASED) return 0;
	if(state != DEVICE_CLAIM_AUTHORITY_REVOKING
			&& atomic_load(&claim->state, ATOMIC_ACQUIRE)
				!= DEVICE_CLAIM_AUTHORITY_REVOKING)
		return -EKEYREVOKED;
	raw_spinlock_acquire(&claim->operation_lock);
	if(claim->pending_revoke_reason == 0) claim->pending_revoke_reason = reason;
	if(claim->cleanup_running) {
		raw_spinlock_release(&claim->operation_lock);
		return -EINPROGRESS;
	}
	claim->cleanup_running = true;
	raw_spinlock_release(&claim->operation_lock);
	int cleanup = 0;
	raw_spinlock_acquire(&claim->operation_lock);
	bool operations_busy = claim->active_operations != 0;
	raw_spinlock_release(&claim->operation_lock);
	if(operations_busy) cleanup = -EBUSY;
	device_claim_irq_resource_object_t *irq = claim->irq_resource;
	if(cleanup == 0 && irq && irq->registered) {
		irq_flags_t irq_flags = authority_irq_lock(&irq->lock);
		bool needs_mask = irq->state == 1 || irq->state == 4
			|| irq->state == 5 || irq->state == 6;
		irq->state = 3;
		authority_irq_unlock(&irq->lock, irq_flags);
		device_claim_irq_wake_waiter(irq, WAIT_RESULT_REVOKED);
		if(needs_mask) {
			cleanup = device_irq_mask(irq->vector, claim_irq_dispatch, irq);
			if(cleanup != 0) {
				irq_flags = authority_irq_lock(&irq->lock);
				if(irq->state == 3) irq->state = 1;
				authority_irq_unlock(&irq->lock, irq_flags);
			}
		}
	}
	if(cleanup == 0 && irq && irq->registered) {
		cleanup = device_irq_unregister(irq->vector, claim_irq_dispatch, irq);
		if(cleanup == -ENOENT) cleanup = 0;
		if(cleanup == 0) irq->registered = false;
	}
	if(cleanup == 0 && irq && irq->vector_allocated) {
		cleanup = external_vector_retire(irq->vector);
		if(cleanup == -ENOENT) cleanup = 0;
		if(cleanup == 0) irq->vector_allocated = false;
	}
	if(cleanup == 0 && irq) {
		claim->irq_resource = NULL;
		kobject_put(&irq->object);
	}
	if(cleanup == 0 && claim->backend && claim->backend->quiesce)
		cleanup = claim->backend->quiesce(claim);
	if(cleanup == 0 && device_claim_authority_mmio_leases_pinned(claim))
		cleanup = -EBUSY;
	if(cleanup == 0) cleanup = device_claim_mmio_revoke_mappings(claim);
	if(cleanup == 0) {
		for(uint16_t i = 0; i < claim->mmio_lease_count; i++)
			if(claim->mmio_leases[i].lease.active)
				physical_resource_registry_lease_release(
					&claim->mmio_leases[i].lease);
	}
	/* 端口租约与 MMIO 租约同一线性化点释放：cleanup 成功才算真正放弃 authority。 */
	if(cleanup == 0) pio_lease_release_owner(claim);
	if(cleanup != 0) {
		raw_spinlock_acquire(&claim->operation_lock);
		claim->cleanup_running = false;
		raw_spinlock_release(&claim->operation_lock);
		queue_reap(claim);
		return cleanup;
	}
	uint32_t terminal_reason = claim->pending_revoke_reason;
	if(claim->published) {
		device_claim_transaction_publish_terminal(claim->transaction,
			DEVICE_CLAIM_TERMINAL_RELEASED, terminal_reason, 0, 0);
		device_claim_transaction_flush_state(claim->transaction);
	}
	catalog_unregister(claim);
	if(claim->owner_subscription.cleanup_debt)
		lifetime_subscription_cleanup_complete(&claim->owner_subscription);
	lifetime_subscription_unbind(&claim->owner_subscription);
	atomic_store(&claim->state, DEVICE_CLAIM_AUTHORITY_RELEASED,
		ATOMIC_RELEASE);
	raw_spinlock_acquire(&claim->operation_lock);
	claim->cleanup_running = false;
	raw_spinlock_release(&claim->operation_lock);
	return 0;
}

void device_claim_authority_reap(size_t budget) {
	while(budget-- != 0) {
		irq_flags_t flags = authority_irq_lock(&reap_lock);
		if(!reap_queue_initialized) {
			list_init(&reap_queue);
			reap_queue_initialized = true;
		}
		list_node_t *node = list_pop(&reap_queue);
		device_claim_authority_t *claim = node ? container_of(node,
			device_claim_authority_t, reap_node) : NULL;
		if(claim) {
			list_init(&claim->reap_node);
			claim->reap_queued = false;
		}
		authority_irq_unlock(&reap_lock, flags);
		if(!claim) break;
		int ret = device_claim_authority_revoke(claim,
			claim->pending_revoke_reason ? claim->pending_revoke_reason : 1);
		if(ret != 0 && atomic_load(&claim->state, ATOMIC_ACQUIRE)
				== DEVICE_CLAIM_AUTHORITY_REVOKING)
			queue_reap(claim);
		kobject_put(&claim->object);
	}
}

void device_claim_authority_fault(device_claim_authority_t *claim,
		uint32_t reason) {
	if(!claim || reason == 0) return;
	uint32_t expected = DEVICE_CLAIM_AUTHORITY_ACTIVE;
	if(atomic_compare_exchange_strong(&claim->state, &expected,
			DEVICE_CLAIM_AUTHORITY_REVOKING, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
		claim->pending_revoke_reason = reason;
	}
	queue_reap(claim);
}

void device_claim_authority_catalog_kill(
		device_discovery_catalog_object_t *catalog) {
	device_claim_authority_t *claims[DEVICE_CLAIM_MAX_TRANSACTIONS] = {0};
	irq_flags_t flags = device_claim_lock_acquire();
	catalog->claims_live = false;
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++) {
		device_claim_authority_t *claim = catalog->committed_claims[i];
		if(claim && kobject_try_get(&claim->object)) claims[i] = claim;
	}
	device_claim_lock_release(flags);
	for(uint32_t i = 0; i < DEVICE_CLAIM_MAX_TRANSACTIONS; i++)
		if(claims[i]) {
			uint32_t expected = 1;
			if(!atomic_compare_exchange_strong(&claims[i]->publication_gate,
					&expected, 2, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
				(void)device_claim_authority_revoke(claims[i], 3);
			kobject_put(&claims[i]->object);
		}
}

void device_claim_control_object_put(device_claim_control_object_t *control) {
	if(control) kobject_put(&control->object);
}

void device_claim_bundle_object_put(device_claim_bundle_object_t *bundle) {
	if(bundle) kobject_put(&bundle->object);
}

void device_claim_mmio_resource_object_put(
		device_claim_mmio_resource_object_t *resource) {
	if(resource) kobject_put(&resource->object);
}

void device_claim_pio_resource_object_put(
		device_claim_pio_resource_object_t *resource) {
	if(resource) kobject_put(&resource->object);
}

void device_claim_irq_resource_object_put(
		device_claim_irq_resource_object_t *resource) {
	if(resource) kobject_put(&resource->object);
}

int device_claim_control_read(device_claim_control_object_t *control,
		zero_experimental_device_receipt_status_record_t *out_status) {
	if(!control || !out_status) return -EINVAL;
	device_claim_receipt_object_t receipt = {
		.transaction = control->claim->transaction,
	};
	return device_claim_receipt_read(&receipt, out_status);
}

int device_claim_control_revoke(device_claim_control_object_t *control,
		uint32_t reason) {
	if(!control || reason == 0) return -EINVAL;
	return device_claim_authority_revoke(control->claim, reason);
}

int device_claim_bundle_describe(device_claim_bundle_object_t *bundle,
		uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags) {
	if(!bundle || flags != 0 || (cursor & 7)) return -EINVAL;
	device_claim_manifest_plan_t *manifest = &bundle->claim->transaction->manifest;
	uint32_t current = 0;
	for(uint16_t i = 0; i < manifest->resource_count; i++) {
		const void *record = &manifest->resources[i].resource;
		uint32_t span = sizeof(manifest->resources[i].resource);
		if(current == cursor) {
			if(capacity == 0) return span;
			if(!buffer) return -EFAULT;
			if(capacity < span) return -EMSGSIZE;
			memcpy(buffer, record, span);
			return span;
		}
		current += span;
	}
	return cursor == current ? 0 : -EINVAL;
}

int64_t device_claim_control_state_read_syscall(process_t *process,
		cap_handle_t control_handle, uintptr_t user_buffer,
		uint64_t capacity, uint64_t flags) {
	if(capacity > UINT32_MAX || flags > UINT32_MAX) return -ERANGE;
	if(flags != 0) return -EINVAL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, control_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_CONTROL,
		ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_READ_STATE, &base);
	if(ret != 0) return ret;
	if(capacity == 0) {
		kobject_put(base);
		return sizeof(zero_experimental_device_receipt_status_record_t);
	}
	if(capacity < sizeof(zero_experimental_device_receipt_status_record_t)) {
		kobject_put(base);
		return -EMSGSIZE;
	}
	zero_experimental_device_receipt_status_record_t status;
	ret = device_claim_control_read(container_of(base,
		device_claim_control_object_t, object), &status);
	kobject_put(base);
	if(ret == 0) ret = copy_to_user((void *)user_buffer, &status, sizeof(status));
	return ret == 0 ? (int64_t)sizeof(status) : ret;
}

int64_t device_claim_control_revoke_syscall(process_t *process,
		cap_handle_t control_handle, uint64_t reason, uint64_t flags) {
	if(reason == 0 || reason > UINT32_MAX || flags > UINT32_MAX) return -EINVAL;
	if(flags != 0) return -EINVAL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, control_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_CONTROL,
		ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_REVOKE, &base);
	if(ret == 0) ret = device_claim_control_revoke(container_of(base,
		device_claim_control_object_t, object), (uint32_t)reason);
	if(base) kobject_put(base);
	return ret;
}

int64_t device_claim_bundle_describe_syscall(process_t *process,
		cap_handle_t bundle_handle, uint64_t cursor, uintptr_t user_buffer,
		uint64_t capacity, uint64_t flags) {
	if(cursor > UINT32_MAX || capacity > UINT32_MAX || flags > UINT32_MAX)
		return -ERANGE;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, bundle_handle,
		KOBJECT_TYPE_DEVICE_RESOURCE_BUNDLE,
		ZERO_EXPERIMENTAL_DEVICE_BUNDLE_RIGHT_DESCRIBE, &base);
	alignas(8) uint8_t record[sizeof(
		zero_experimental_device_proposal_resource_record_t)];
	uint32_t kernel_capacity = capacity > sizeof(record)
		? sizeof(record) : (uint32_t)capacity;
	if(ret == 0) ret = device_claim_bundle_describe(container_of(base,
		device_claim_bundle_object_t, object), (uint32_t)cursor,
		capacity == 0 ? NULL : record, kernel_capacity, (uint32_t)flags);
	if(base) kobject_put(base);
	if(ret <= 0 || capacity == 0) return ret;
	int copy_ret = copy_to_user((void *)user_buffer, record, (uint32_t)ret);
	return copy_ret == 0 ? ret : copy_ret;
}
