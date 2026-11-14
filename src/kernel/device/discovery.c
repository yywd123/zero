#include <kernel/device_discovery.h>

#include <drv/pci.h>
#include <drv/pci.h>

#include <kernel/panic.h>
#include <utils/memutils.h>

static irq_flags_t discovery_lock_acquire(device_discovery_domain_t *domain) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&domain->lock.raw);
	return 0;
#else
	return ranked_spinlock_acquire(&domain->lock);
#endif
}

static void discovery_lock_release(device_discovery_domain_t *domain,
		irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&domain->lock.raw);
#else
	ranked_spinlock_release(&domain->lock, flags);
#endif
}

#define ranked_spinlock_acquire(lock_ptr) \
	discovery_lock_acquire(container_of(lock_ptr, device_discovery_domain_t, lock))
#define ranked_spinlock_release(lock_ptr, flags) \
	discovery_lock_release(\
		container_of(lock_ptr, device_discovery_domain_t, lock), flags)

#define DEVICE_DISCOVERY_OPERATION_CLOSING (UINT32_C(1) << 31)
#define DEVICE_DISCOVERY_OPERATION_FINALIZING (UINT32_C(1) << 30)
#define DEVICE_DISCOVERY_OPERATION_CLOSED (UINT32_C(1) << 29)
#define DEVICE_DISCOVERY_OPERATION_ACTIVE_MASK \
	(~(DEVICE_DISCOVERY_OPERATION_CLOSING \
		| DEVICE_DISCOVERY_OPERATION_FINALIZING \
		| DEVICE_DISCOVERY_OPERATION_CLOSED))

static bool operation_enter(uint32_t *state) {
	uint32_t observed = atomic_load(state, ATOMIC_ACQUIRE);
	for(;;) {
		if(observed & (DEVICE_DISCOVERY_OPERATION_CLOSING
				| DEVICE_DISCOVERY_OPERATION_FINALIZING
				| DEVICE_DISCOVERY_OPERATION_CLOSED))
			return false;
		if((observed & DEVICE_DISCOVERY_OPERATION_ACTIVE_MASK)
				== DEVICE_DISCOVERY_OPERATION_ACTIVE_MASK)
			return false;
		uint32_t desired = observed + 1;
		if(atomic_compare_exchange_weak(state, &observed, desired,
				ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			return true;
	}
}

static void operation_leave(uint32_t *state) {
	atomic_sub_fetch(state, 1, ATOMIC_RELEASE);
}

static bool operation_claim_close(uint32_t *state) {
	uint32_t observed = atomic_load(state, ATOMIC_ACQUIRE);
	for(;;) {
		if(observed & DEVICE_DISCOVERY_OPERATION_CLOSED) return false;
		if(observed & DEVICE_DISCOVERY_OPERATION_FINALIZING) return false;
		if(observed & DEVICE_DISCOVERY_OPERATION_CLOSING)
			break;
		uint32_t desired = observed | DEVICE_DISCOVERY_OPERATION_CLOSING;
		if(atomic_compare_exchange_weak(state, &observed, desired,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
			observed = desired;
			break;
		}
	}
	if(observed & DEVICE_DISCOVERY_OPERATION_ACTIVE_MASK) return false;
	uint32_t expected = DEVICE_DISCOVERY_OPERATION_CLOSING;
	return atomic_compare_exchange_strong(state, &expected,
		DEVICE_DISCOVERY_OPERATION_CLOSING
			| DEVICE_DISCOVERY_OPERATION_FINALIZING,
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE);
}

static bool identity_valid(const zero_experimental_device_identity_t *identity) {
	return identity && (identity->low != 0 || identity->high != 0);
}

static device_discovery_slot_t *find_slot(device_discovery_domain_t *domain,
		const device_discovery_locator_t *locator) {
	for(uint32_t i = 0; i < DEVICE_DISCOVERY_MAX_DEVICES; i++)
		if(domain->slots[i].used
				&& device_discovery_locator_equal(
					&domain->slots[i].publication.locator, locator))
			return &domain->slots[i];
	return NULL;
}

static int locator_validate(const device_discovery_locator_t *locator) {
	if(!locator || locator->reserved0 || locator->reserved1
			|| locator->reserved2 || locator->pci_reserved)
		return -EINVAL;
	if(locator->kind == DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION) {
		if(locator->segment != 0 || locator->device > 31
				|| locator->function > 7
				|| locator->firmware_hid != 0
				|| locator->firmware_uid != 0
				|| locator->firmware_flags != 0)
			return -EINVAL;
		uint32_t id = pci_read_config_segment(locator->segment, locator->bus,
			locator->device, locator->function, 0, 4);
		if(id == UINT32_MAX || (id & UINT32_C(0xffff)) == UINT32_C(0xffff))
			return -ENOENT;
		if(locator->vendor_id != (uint16_t)(id & UINT32_C(0xffff))
				|| locator->device_id != (uint16_t)(id >> 16))
			return -EINVAL;
		uint32_t class = pci_read_config_segment(locator->segment,
			locator->bus, locator->device, locator->function, 8, 4);
		if(class == UINT32_MAX
				|| locator->revision != (uint8_t)(class & UINT32_C(0xff))
				|| locator->prog_if != (uint8_t)((class >> 8) & UINT32_C(0xff))
				|| locator->subclass != (uint8_t)((class >> 16) & UINT32_C(0xff))
				|| locator->class_code != (uint8_t)(class >> 24))
			return -EINVAL;
		return 0;
	}
	if(locator->kind == DEVICE_DISCOVERY_LOCATOR_FIRMWARE_DEVICE) {
		/*
		 * Kernel 没有 AML 解释器，读不了 _HID/_UID，所以这里只校验结构：
		 * HID 是 8 个可打印 ASCII，UID 与"是否声明过"自洽，PCI 字段必须空。
		 * 该设备在固件里是否真的拥有这些资源由 root 的 uACPI 结果担保，
		 * evidence 因此只能是 PROVIDER_ATTESTED。
		 */
		if(locator->segment != 0 || locator->bus != 0 || locator->device != 0
				|| locator->function != 0 || locator->vendor_id != 0
				|| locator->device_id != 0 || locator->revision != 0
				|| locator->class_code != 0 || locator->subclass != 0
				|| locator->prog_if != 0)
			return -EINVAL;
		if(locator->firmware_flags
				& ~ZERO_EXPERIMENTAL_DEVICE_FIRMWARE_FLAG_UID_DECLARED)
			return -EINVAL;
		if((locator->firmware_flags
				& ZERO_EXPERIMENTAL_DEVICE_FIRMWARE_FLAG_UID_DECLARED) == 0
				&& locator->firmware_uid != 0)
			return -EINVAL;
		uint64_t hid = locator->firmware_hid;
		if(hid == 0) return -EINVAL;
		/* 短 HID（如 7 字符 PNP0501）用 0 右填充；0 之后不允许再出现字符。 */
		bool padding = false;
		for(unsigned i = 0; i < 8; i++) {
			uint8_t c = (uint8_t)(hid >> (56 - i * 8));
			if(c == 0) { padding = true; continue; }
			if(padding || c < 0x20 || c > 0x7e) return -EINVAL;
		}
		return 0;
	}
	return -EINVAL;
}

static zero_experimental_device_identity_t locator_identity(
		const device_discovery_locator_t *locator) {
	if(locator->kind == DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION)
		return (zero_experimental_device_identity_t) {
			.low = ((uint64_t)locator->segment << 32)
				| ((uint64_t)locator->bus << 24)
				| ((uint64_t)locator->device << 8)
				| locator->function,
			.high = DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION,
		};
	if(locator->kind == DEVICE_DISCOVERY_LOCATOR_FIRMWARE_DEVICE)
		return (zero_experimental_device_identity_t) {
			.low = locator->firmware_hid,
			.high = ((uint64_t)DEVICE_DISCOVERY_LOCATOR_FIRMWARE_DEVICE << 32)
				| locator->firmware_uid,
		};
	return (zero_experimental_device_identity_t) { 0 };
}

void device_discovery_domain_init(device_discovery_domain_t *domain) {
	if(!domain) return;
	memset(domain, 0, sizeof(*domain));
	ranked_spinlock_init(&domain->lock, LOCK_RANK_DEVICE_DISCOVERY,
		"device.discovery");
	domain->live = true;
	domain->implementation_refs = 1;
}

void device_discovery_domain_kill(device_discovery_domain_t *domain) {
	if(!domain) return;
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	domain->live = false;
	ranked_spinlock_release(&domain->lock, flags);
}

bool device_discovery_domain_release(device_discovery_domain_t *domain) {
	if(!domain) return true;
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(domain->live || domain->implementation_refs != 1) {
		ranked_spinlock_release(&domain->lock, flags);
		return false;
	}
	domain->implementation_refs--;
	bool released = domain->implementation_refs == 0;
	ranked_spinlock_release(&domain->lock, flags);
	return released;
}

static int validate_resource(const device_discovery_resource_t *resource) {
	if(resource->key == 0 || resource->length == 0
			|| resource->operation_rights == 0
			|| resource->minimum_granularity == 0
			|| resource->resource_epoch == 0
			|| resource->flags != 0 || resource->policy_flags != 0)
		return -EINVAL;
	switch(resource->type) {
		case DEVICE_DISCOVERY_RESOURCE_PIO:
			if(resource->operation_rights
					& ~ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK
					|| resource->minimum_granularity != 1
					|| resource->policy0 == 0
					|| (resource->policy0
						& ~ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK)
					|| resource->policy1 != 0
					|| resource->detail.pio.base > UINT64_MAX - resource->length
					|| resource->detail.pio.length != resource->length
					|| resource->detail.pio.width_mask != resource->policy0)
				return -ENOTSUP;
			break;
		case DEVICE_DISCOVERY_RESOURCE_MMIO:
			if(resource->operation_rights
					!= ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP
					|| (resource->minimum_granularity & 4095)
					|| resource->length % resource->minimum_granularity != 0
					|| resource->policy0 != resource->minimum_granularity
					|| resource->policy1
						!= ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC
					|| (resource->detail.mmio.physical_base
						% resource->minimum_granularity) != 0
					|| resource->detail.mmio.physical_base
						> UINT64_MAX - resource->length
					|| resource->detail.mmio.length != resource->length
					|| resource->detail.mmio.page_granularity
						!= resource->minimum_granularity
					|| resource->detail.mmio.cache_policy
						!= ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC)
				return -ENOTSUP;
			break;
		case DEVICE_DISCOVERY_RESOURCE_IRQ:
			if(resource->operation_rights
					& ~ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK
					|| resource->minimum_granularity != 1
					|| (resource->policy0
							!= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE
						&& resource->policy0
							!= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_EDGE_COUNT)
					|| resource->policy1 != 0
					|| resource->detail.irq.route_kind
						!= ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI
					|| (resource->detail.irq.trigger
						!= ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL
						&& resource->detail.irq.trigger
							!= ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_EDGE)
					|| (resource->detail.irq.polarity
						!= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH
						&& resource->detail.irq.polarity
							!= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_LOW))
				return -ENOTSUP;
			break;
		default:
			return -ENOTSUP;
	}
	return 0;
}

static int validate_private_binding(
		const device_discovery_private_binding_t *binding) {
	if(binding->flags & ~DEVICE_DISCOVERY_PRIVATE_FLAG_MASK
			|| binding->reserved8 != 0 || binding->reserved32 != 0)
		return -EINVAL;
	if(binding->flags == 0)
		return binding->group_generation == 0 && binding->segment == 0
			&& binding->requester_id == 0 && binding->group_member_count == 0
			&& binding->bus == 0 && binding->device == 0
			&& binding->function == 0 ? 0 : -EINVAL;
	if(!(binding->flags & DEVICE_DISCOVERY_PRIVATE_PCI_BINDING)) return -EINVAL;
	uint16_t requester_id;
	if(!pci_requester_id_checked(binding->bus, binding->device,
			binding->function, &requester_id)
			|| requester_id != binding->requester_id)
		return -EINVAL;
	if(binding->flags & DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON)
		return binding->group_member_count == 1
			&& binding->group_generation != 0 ? 0 : -EINVAL;
	return binding->group_member_count == 0 && binding->group_generation == 0
		? 0 : -EINVAL;
}

int device_discovery_publish(device_discovery_domain_t *domain,
		const device_discovery_publication_t *publication) {
	if(!domain || !publication
			|| !identity_valid(&publication->class_identity)
			|| publication->resource_count > DEVICE_DISCOVERY_MAX_RESOURCES
			|| publication->property_count > DEVICE_DISCOVERY_MAX_PROPERTIES
			|| (publication->flags & ~ZERO_EXPERIMENTAL_DEVICE_FLAG_MASK))
		return -EINVAL;
	int locator_ret = locator_validate(&publication->locator);
	if(locator_ret != 0) return locator_ret;
	int private_ret = validate_private_binding(&publication->private_binding);
	if(private_ret != 0) return private_ret;
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!domain->live) {
		ranked_spinlock_release(&domain->lock, flags);
		return -EPERM;
	}
	device_discovery_slot_t *slot = find_slot(domain, &publication->locator);
	if(slot && !slot->present) {
		ranked_spinlock_release(&domain->lock, flags);
		return -ENOTSUP;
	}
	if(!slot) {
		for(uint32_t i = 0; i < DEVICE_DISCOVERY_MAX_DEVICES; i++)
			if(!domain->slots[i].used) {
				slot = &domain->slots[i];
				break;
			}
	}
	for(uint16_t i = 0; i < publication->property_count; i++) {
		const device_discovery_property_t *property = &publication->properties[i];
		bool valid = property->namespace_id
			== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM
			? property->key == ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE
			: property->namespace_id
				== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI
				&& property->key >= ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID
				&& property->key <= ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_PROG_IF;
		if(!valid) {
			ranked_spinlock_release(&domain->lock, flags);
			return -ENOTSUP;
		}
		if(i != 0) {
			const device_discovery_property_t *prior
				= &publication->properties[i - 1];
			if(property->namespace_id < prior->namespace_id
					|| (property->namespace_id == prior->namespace_id
						&& property->key <= prior->key)) {
				ranked_spinlock_release(&domain->lock, flags);
				return -EINVAL;
			}
		}
	}
	if(!slot) {
		ranked_spinlock_release(&domain->lock, flags);
		return -ENOSPC;
	}
	for(uint16_t i = 0; i < publication->resource_count; i++) {
		const device_discovery_resource_t *resource = &publication->resources[i];
		int resource_ret = validate_resource(resource);
		if(resource_ret != 0) {
			ranked_spinlock_release(&domain->lock, flags);
			return resource_ret;
		}
		if(i != 0 && publication->resources[i - 1].key >= resource->key) {
			ranked_spinlock_release(&domain->lock, flags);
			return publication->resources[i - 1].key == resource->key
				? -EEXIST : -EINVAL;
		}
	}
	if(domain->next_publication_ticket == UINT64_MAX
			|| domain->topology_generation == UINT64_MAX
			|| (slot && (slot->publication.generation == UINT64_MAX
				|| slot->incarnation == UINT64_MAX))) {
		ranked_spinlock_release(&domain->lock, flags);
		return -EOVERFLOW;
	}
	uint64_t generation = slot ? slot->publication.generation + 1 : 1;
	uint64_t incarnation = slot ? slot->incarnation : 1;
	uint64_t ticket = domain->next_publication_ticket + 1;
	domain->next_publication_ticket = ticket;
	domain->topology_generation++;
	slot->publication = *publication;
	slot->publication.identity = locator_identity(&publication->locator);
	slot->publication.generation = generation;
	slot->publication.topology_generation = domain->topology_generation;
	slot->incarnation = incarnation;
	slot->generation_floor = generation;
	slot->publication_ticket = ticket;
	slot->used = true;
	slot->present = true;
	ranked_spinlock_release(&domain->lock, flags);
	return 0;
}

static bool device_identity_equal(zero_experimental_device_identity_t a,
		zero_experimental_device_identity_t b) {
	return a.low == b.low && a.high == b.high;
}

static bool resource_equal(const device_discovery_resource_t *a,
		const device_discovery_resource_t *b) {
	if(a->key != b->key || a->length != b->length
			|| a->operation_rights != b->operation_rights
			|| a->minimum_granularity != b->minimum_granularity
			|| a->resource_epoch != b->resource_epoch
			|| a->policy0 != b->policy0 || a->policy1 != b->policy1
			|| a->type != b->type || a->flags != b->flags
			|| a->policy_flags != b->policy_flags)
		return false;
	switch(a->type) {
	case DEVICE_DISCOVERY_RESOURCE_PIO:
		return a->detail.pio.base == b->detail.pio.base
			&& a->detail.pio.length == b->detail.pio.length
			&& a->detail.pio.width_mask == b->detail.pio.width_mask;
	case DEVICE_DISCOVERY_RESOURCE_MMIO:
		return a->detail.mmio.physical_base == b->detail.mmio.physical_base
			&& a->detail.mmio.length == b->detail.mmio.length
			&& a->detail.mmio.page_granularity
				== b->detail.mmio.page_granularity
			&& a->detail.mmio.cache_policy == b->detail.mmio.cache_policy;
	case DEVICE_DISCOVERY_RESOURCE_IRQ:
		return a->detail.irq.route_kind == b->detail.irq.route_kind
			&& a->detail.irq.source == b->detail.irq.source
			&& a->detail.irq.trigger == b->detail.irq.trigger
			&& a->detail.irq.polarity == b->detail.irq.polarity;
	default:
		return false;
	}
}

static bool binding_equal(const device_discovery_private_binding_t *a,
		const device_discovery_private_binding_t *b) {
	return a->group_generation == b->group_generation
		&& a->flags == b->flags && a->segment == b->segment
		&& a->requester_id == b->requester_id
		&& a->group_member_count == b->group_member_count
		&& a->bus == b->bus && a->device == b->device
		&& a->function == b->function && a->reserved8 == b->reserved8
		&& a->reserved32 == b->reserved32;
}

static bool publication_same(const device_discovery_publication_t *a,
		const device_discovery_publication_t *b) {
	if(!device_discovery_locator_equal(&a->locator, &b->locator)
			|| !device_identity_equal(a->class_identity, b->class_identity)
			|| a->flags != b->flags || a->resource_count != b->resource_count
			|| a->property_count != b->property_count
			|| !binding_equal(&a->private_binding, &b->private_binding))
		return false;
	for(uint16_t i = 0; i < a->property_count; i++)
		if(a->properties[i].namespace_id != b->properties[i].namespace_id
				|| a->properties[i].key != b->properties[i].key
				|| a->properties[i].value != b->properties[i].value)
			return false;
	for(uint16_t i = 0; i < a->resource_count; i++)
		if(!resource_equal(&a->resources[i], &b->resources[i]))
			return false;
	return true;
}

int device_discovery_publish_checked(device_discovery_domain_t *domain,
		const device_discovery_publication_t *publication,
		uint64_t expected_generation) {
	if(!domain || !publication) return -EINVAL;
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!domain->live) {
		ranked_spinlock_release(&domain->lock, flags);
		return -EPERM;
	}
	if(domain->publish_in_progress) {
		ranked_spinlock_release(&domain->lock, flags);
		return -EBUSY;
	}
	device_discovery_slot_t *slot = find_slot(domain, &publication->locator);
	if(expected_generation == 0) {
		if(slot && slot->present) {
			ranked_spinlock_release(&domain->lock, flags);
			return -EEXIST;
		}
		if(slot) {
			ranked_spinlock_release(&domain->lock, flags);
			return -ENOTSUP;
		}
	} else {
		if(!slot || !slot->present
				|| slot->publication.generation != expected_generation) {
			ranked_spinlock_release(&domain->lock, flags);
			return -ESTALE;
		}
		if(!publication_same(&slot->publication, publication)) {
			ranked_spinlock_release(&domain->lock, flags);
			return -ENOTSUP;
		}
	}
	domain->publish_in_progress = true;
	ranked_spinlock_release(&domain->lock, flags);
	int ret = device_discovery_publish(domain, publication);
	flags = ranked_spinlock_acquire(&domain->lock);
	domain->publish_in_progress = false;
	ranked_spinlock_release(&domain->lock, flags);
	return ret;
}

int device_discovery_publish_initial(device_discovery_domain_t *domain,
		const device_discovery_publication_t *publication) {
	return device_discovery_publish_checked(domain, publication, 0);
}

int device_discovery_remove(device_discovery_domain_t *domain,
		const device_discovery_locator_t *locator) {
	if(!domain || !locator) return -EINVAL;
	/* 退休/换代协议（P7）未裁决；本 epoch 不实现。 */
	return -ENOTSUP;
}

int device_discovery_scan_open(device_discovery_domain_t *domain,
		bool include_hardware_details, device_discovery_scan_t *scan) {
	if(!domain || !scan) return -EINVAL;
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!domain->live) {
		ranked_spinlock_release(&domain->lock, flags);
		return -EPERM;
	}
	if(domain->live_scans >= DEVICE_DISCOVERY_MAX_SCANS) {
		ranked_spinlock_release(&domain->lock, flags);
		return -EDQUOT;
	}
	memset(scan, 0, sizeof(*scan));
	scan->domain = domain;
	scan->next_ticket = 1;
	scan->open = true;
	scan->include_hardware_details = include_hardware_details;
	domain->live_scans++;
	domain->implementation_refs++;
	ranked_spinlock_release(&domain->lock, flags);
	return 0;
}

bool device_discovery_scan_close(device_discovery_scan_t *scan) {
	if(!scan) return true;
	if(atomic_load(&scan->operation_state, ATOMIC_ACQUIRE)
			& DEVICE_DISCOVERY_OPERATION_CLOSED)
		return true;
	if(!operation_claim_close(&scan->operation_state)) return false;
	device_discovery_domain_t *domain = scan->domain;
	if(!domain) {
		atomic_store(&scan->operation_state, DEVICE_DISCOVERY_OPERATION_CLOSED,
			ATOMIC_RELEASE);
		return true;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!scan->open) {
		ranked_spinlock_release(&domain->lock, flags);
		scan->domain = NULL;
		atomic_store(&scan->operation_state, DEVICE_DISCOVERY_OPERATION_CLOSED,
			ATOMIC_RELEASE);
		return true;
	}
	if(domain->live_scans == 0 || domain->implementation_refs <= 1) {
		ranked_spinlock_release(&domain->lock, flags);
		return false;
	}
	domain->live_scans--;
	domain->implementation_refs--;
	scan->open = false;
	scan->domain = NULL;
	ranked_spinlock_release(&domain->lock, flags);
	atomic_store(&scan->operation_state, DEVICE_DISCOVERY_OPERATION_CLOSED,
		ATOMIC_RELEASE);
	return true;
}

static int append_record(device_discovery_view_t *view, const void *record,
		uint32_t span) {
	if(view->record_bytes > DEVICE_DISCOVERY_MAX_RECORD_BYTES - span)
		return -E2BIG;
	memcpy(view->records + view->record_bytes, record, span);
	view->record_bytes += span;
	return 0;
}

static int build_view(device_discovery_domain_t *domain,
		const device_discovery_slot_t *slot, bool include_hardware_details,
		device_discovery_view_t *view) {
	if(domain->live_views >= DEVICE_DISCOVERY_MAX_VIEWS) return -EDQUOT;
	memset(view, 0, sizeof(*view));
	zero_experimental_device_summary_record_t summary = {
		.header = {
			.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(summary),
		},
		.identity = slot->publication.identity,
		.generation = slot->publication.generation,
		.topology_generation = slot->publication.topology_generation,
		.class_identity = slot->publication.class_identity,
		.flags = slot->publication.flags,
		.resource_count = slot->publication.resource_count,
		.property_count = slot->publication.property_count,
	};
	int ret = append_record(view, &summary, sizeof(summary));
	if(ret != 0) return ret;
	zero_experimental_device_locator_record_t locator_record = {
		.header = {
			.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_LOCATOR,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(locator_record),
		},
		.kind = slot->publication.locator.kind,
		.evidence = slot->publication.locator.kind
			== DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION
			? ZERO_EXPERIMENTAL_DEVICE_LOCATOR_EVIDENCE_KERNEL_VERIFIED
			: ZERO_EXPERIMENTAL_DEVICE_LOCATOR_EVIDENCE_PROVIDER_ATTESTED,
		.segment = slot->publication.locator.segment,
		.bus = slot->publication.locator.bus,
		.device = slot->publication.locator.device,
		.function = slot->publication.locator.function,
		.vendor_id = slot->publication.locator.vendor_id,
		.device_id = slot->publication.locator.device_id,
		.revision = slot->publication.locator.revision,
		.class_code = slot->publication.locator.class_code,
		.subclass = slot->publication.locator.subclass,
		.prog_if = slot->publication.locator.prog_if,
		.firmware_hid = slot->publication.locator.firmware_hid,
		.firmware_uid = slot->publication.locator.firmware_uid,
		.firmware_flags = slot->publication.locator.firmware_flags,
	};
	ret = append_record(view, &locator_record, sizeof(locator_record));
	if(ret != 0) return ret;
	for(uint16_t i = 0; i < slot->publication.property_count; i++) {
		const device_discovery_property_t *property
			= &slot->publication.properties[i];
		zero_experimental_device_property_u32_record_t record = {
			.header = {
				.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_PROPERTY,
				.size = 36,
			},
			.namespace_id = property->namespace_id,
			.key = property->key,
			.value_type = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_VALUE_U32,
			.value_length = 4,
			.value = property->value,
		};
		ret = append_record(view, &record, sizeof(record));
		if(ret != 0) return ret;
	}
	for(uint16_t i = 0; i < slot->publication.resource_count; i++) {
		const device_discovery_resource_t *resource
			= &slot->publication.resources[i];
		zero_experimental_device_view_resource_record_t record = {
			.header = {
				.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_VIEW_RESOURCE,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(record),
			},
			.resource_key = resource->key,
			.resource_type = resource->type,
			.resource_flags = resource->flags,
			.policy_flags = resource->policy_flags,
			.operation_rights = resource->operation_rights,
			.logical_length = resource->length,
			.minimum_granularity = resource->minimum_granularity,
			.policy0 = resource->policy0,
			.policy1 = resource->policy1,
			.owning_identity = slot->publication.identity,
			.owning_generation = slot->publication.generation,
			.resource_epoch = resource->resource_epoch,
		};
		ret = append_record(view, &record, sizeof(record));
		if(ret != 0) return ret;
		if(!include_hardware_details) continue;
		if(resource->type == DEVICE_DISCOVERY_RESOURCE_PIO) {
			zero_experimental_device_pio_detail_record_t detail = {
				.header = {
					.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL,
					.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
						| ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL,
					.size = sizeof(detail),
				},
				.resource_key = resource->key,
				.base = resource->detail.pio.base,
				.length = resource->detail.pio.length,
				.width_mask = resource->detail.pio.width_mask,
			};
			ret = append_record(view, &detail, sizeof(detail));
		} else if(resource->type == DEVICE_DISCOVERY_RESOURCE_MMIO) {
			zero_experimental_device_mmio_detail_record_t detail = {
				.header = {
					.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_MMIO_DETAIL,
					.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
						| ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL,
					.size = sizeof(detail),
				},
				.resource_key = resource->key,
				.physical_base = resource->detail.mmio.physical_base,
				.length = resource->detail.mmio.length,
				.page_granularity = resource->detail.mmio.page_granularity,
				.cache_policy = resource->detail.mmio.cache_policy,
			};
			ret = append_record(view, &detail, sizeof(detail));
		} else {
			zero_experimental_device_irq_detail_record_t detail = {
				.header = {
					.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL,
					.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
						| ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL,
					.size = sizeof(detail),
				},
				.resource_key = resource->key,
				.route_kind = resource->detail.irq.route_kind,
				.source = resource->detail.irq.source,
				.trigger = resource->detail.irq.trigger,
				.polarity = resource->detail.irq.polarity,
			};
			ret = append_record(view, &detail, sizeof(detail));
		}
		if(ret != 0) return ret;
	}
	view->domain = domain;
	view->identity = slot->publication.identity;
	view->locator = slot->publication.locator;
	view->generation = slot->publication.generation;
	view->incarnation = slot->incarnation;
	view->topology_generation = slot->publication.topology_generation;
	view->private_binding = slot->publication.private_binding;
	view->open = true;
	domain->live_views++;
	domain->implementation_refs++;
	return 0;
}

int device_discovery_scan_next(device_discovery_scan_t *scan,
		device_discovery_view_t *view) {
	int ret = device_discovery_scan_prepare_next(scan, view);
	if(ret != 1) return ret;
	ret = device_discovery_scan_finish_next(scan, true);
	if(ret != 0) {
		device_discovery_view_close(view);
		return ret;
	}
	return 1;
}

int device_discovery_scan_probe_next(device_discovery_scan_t *scan) {
	if(!scan) return -EINVAL;
	if(!operation_enter(&scan->operation_state)) return -EBADF;
	device_discovery_domain_t *domain = scan->domain;
	if(!domain) {
		operation_leave(&scan->operation_state);
		return -EBADF;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!scan->open) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return -EBADF;
	}
	if(!domain->live) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return -EPERM;
	}
	if(scan->next_pending) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return -EBUSY;
	}
	if(scan->end) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return 0;
	}
	for(uint32_t i = 0; i < DEVICE_DISCOVERY_MAX_DEVICES; i++) {
		device_discovery_slot_t *slot = &domain->slots[i];
		if(slot->used && slot->present
				&& slot->publication_ticket >= scan->next_ticket) {
			ranked_spinlock_release(&domain->lock, flags);
			operation_leave(&scan->operation_state);
			return 1;
		}
	}
	scan->end = true;
	ranked_spinlock_release(&domain->lock, flags);
	operation_leave(&scan->operation_state);
	return 0;
}

int device_discovery_scan_prepare_next(device_discovery_scan_t *scan,
		device_discovery_view_t *view) {
	if(!scan || !view) return -EINVAL;
	if(!operation_enter(&scan->operation_state)) return -EBADF;
	device_discovery_domain_t *domain = scan->domain;
	if(!domain) {
		operation_leave(&scan->operation_state);
		return -EBADF;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!scan->open) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return -EBADF;
	}
	if(!domain->live) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return -EPERM;
	}
	if(scan->next_pending) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return -EBUSY;
	}
	if(scan->end) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return 0;
	}
	device_discovery_slot_t *selected = NULL;
	for(uint32_t i = 0; i < DEVICE_DISCOVERY_MAX_DEVICES; i++) {
		device_discovery_slot_t *slot = &domain->slots[i];
		if(!slot->used || !slot->present
				|| slot->publication_ticket < scan->next_ticket)
			continue;
		if(!selected || slot->publication_ticket < selected->publication_ticket)
			selected = slot;
	}
	if(!selected) {
		scan->end = true;
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return 0;
	}
	int ret = build_view(domain, selected,
		scan->include_hardware_details, view);
	if(ret != 0) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return ret;
	}
	scan->next_pending = true;
	scan->pending_ticket = selected->publication_ticket;
	ranked_spinlock_release(&domain->lock, flags);
	operation_leave(&scan->operation_state);
	return 1;
}

static void device_discovery_scan_finish_locked(device_discovery_scan_t *scan,
		bool commit) {
	if(!scan || !scan->open || !scan->next_pending)
		panic("device discovery: invalid locked scan finish");
	if(commit) {
		if(scan->pending_ticket == UINT64_MAX) scan->end = true;
		else scan->next_ticket = scan->pending_ticket + 1;
	}
	scan->next_pending = false;
	scan->pending_ticket = 0;
}

int device_discovery_scan_finish_next(device_discovery_scan_t *scan,
		bool commit) {
	if(!scan) return -EINVAL;
	if(!operation_enter(&scan->operation_state)) return -EBADF;
	device_discovery_domain_t *domain = scan->domain;
	if(!domain) {
		operation_leave(&scan->operation_state);
		return -EBADF;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!scan->open || !scan->next_pending) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return -EINVAL;
	}
	device_discovery_scan_finish_locked(scan, commit);
	ranked_spinlock_release(&domain->lock, flags);
	operation_leave(&scan->operation_state);
	return 0;
}

int device_discovery_scan_commit_acquire(device_discovery_scan_t *scan,
		device_discovery_scan_commit_guard_t *guard) {
	if(!scan || !guard) return -EINVAL;
	*guard = (device_discovery_scan_commit_guard_t){0};
	if(!operation_enter(&scan->operation_state)) return -EBADF;
	device_discovery_domain_t *domain = scan->domain;
	if(!domain) {
		operation_leave(&scan->operation_state);
		return -EBADF;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	int ret = !domain->live ? -EOBJCLOSED
		: !scan->open || !scan->next_pending ? -ESTALE : 0;
	if(ret != 0) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&scan->operation_state);
		return ret;
	}
	*guard = (device_discovery_scan_commit_guard_t) {
		.scan = scan,
		.domain = domain,
		.irq_flags = flags,
		.active = true,
	};
	return 0;
}

void device_discovery_scan_commit_finish(
		device_discovery_scan_commit_guard_t *guard, bool commit) {
	if(!guard || !guard->active || guard->finished || !guard->scan)
		panic("device discovery: invalid scan commit finish");
	device_discovery_scan_finish_locked(guard->scan, commit);
	guard->finished = true;
}

void device_discovery_scan_commit_release(
		device_discovery_scan_commit_guard_t *guard) {
	if(!guard || !guard->active || !guard->finished || !guard->scan
			|| !guard->domain)
		panic("device discovery: invalid scan commit release");
	device_discovery_scan_t *scan = guard->scan;
	ranked_spinlock_release(&guard->domain->lock, guard->irq_flags);
	operation_leave(&scan->operation_state);
	*guard = (device_discovery_scan_commit_guard_t){0};
}

bool device_discovery_view_close(device_discovery_view_t *view) {
	if(!view) return true;
	if(atomic_load(&view->operation_state, ATOMIC_ACQUIRE)
			& DEVICE_DISCOVERY_OPERATION_CLOSED)
		return true;
	if(!operation_claim_close(&view->operation_state)) return false;
	device_discovery_domain_t *domain = view->domain;
	if(!domain) {
		atomic_store(&view->operation_state, DEVICE_DISCOVERY_OPERATION_CLOSED,
			ATOMIC_RELEASE);
		return true;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!view->open) {
		ranked_spinlock_release(&domain->lock, flags);
		view->domain = NULL;
		atomic_store(&view->operation_state, DEVICE_DISCOVERY_OPERATION_CLOSED,
			ATOMIC_RELEASE);
		return true;
	}
	if(domain->live_views == 0 || domain->implementation_refs <= 1) {
		ranked_spinlock_release(&domain->lock, flags);
		return false;
	}
	domain->live_views--;
	domain->implementation_refs--;
	view->open = false;
	view->domain = NULL;
	ranked_spinlock_release(&domain->lock, flags);
	atomic_store(&view->operation_state, DEVICE_DISCOVERY_OPERATION_CLOSED,
		ATOMIC_RELEASE);
	return true;
}

int device_discovery_view_describe(device_discovery_view_t *view,
		uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags) {
	if(!view || flags != 0 || (cursor & 7)) return -EINVAL;
	if(!operation_enter(&view->operation_state)) return -EBADF;
	device_discovery_domain_t *domain = view->domain;
	if(!domain) {
		operation_leave(&view->operation_state);
		return -EBADF;
	}
	irq_flags_t lock_flags = ranked_spinlock_acquire(&domain->lock);
	if(!view->open) {
		ranked_spinlock_release(&domain->lock, lock_flags);
		operation_leave(&view->operation_state);
		return -EBADF;
	}
	if(cursor == view->record_bytes) {
		ranked_spinlock_release(&domain->lock, lock_flags);
		operation_leave(&view->operation_state);
		return 0;
	}
	if(cursor > view->record_bytes) {
		ranked_spinlock_release(&domain->lock, lock_flags);
		operation_leave(&view->operation_state);
		return -EINVAL;
	}
	uint32_t current = 0;
	while(current < view->record_bytes) {
		zero_experimental_device_record_header_t header;
		memcpy(&header, view->records + current, sizeof(header));
		uint32_t span = (header.size + 7) & ~7U;
		if(current == cursor) {
			if(capacity == 0) {
				ranked_spinlock_release(&domain->lock, lock_flags);
				operation_leave(&view->operation_state);
				return (int)span;
			}
			if(!buffer) {
				ranked_spinlock_release(&domain->lock, lock_flags);
				operation_leave(&view->operation_state);
				return -EFAULT;
			}
			if(capacity < span) {
				ranked_spinlock_release(&domain->lock, lock_flags);
				operation_leave(&view->operation_state);
				return -EMSGSIZE;
			}
			memcpy(buffer, view->records + current, span);
			ranked_spinlock_release(&domain->lock, lock_flags);
			operation_leave(&view->operation_state);
			return (int)span;
		}
		current += span;
	}
	ranked_spinlock_release(&domain->lock, lock_flags);
	operation_leave(&view->operation_state);
	return -EINVAL;
}

int device_discovery_view_revalidate(device_discovery_view_t *view) {
	if(!view) return -EINVAL;
	if(!operation_enter(&view->operation_state)) return -EBADF;
	device_discovery_domain_t *domain = view->domain;
	if(!domain) {
		operation_leave(&view->operation_state);
		return -EBADF;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	if(!view->open) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&view->operation_state);
		return -EBADF;
	}
	if(!domain->live) {
		ranked_spinlock_release(&domain->lock, flags);
		operation_leave(&view->operation_state);
		return -EPERM;
	}
	device_discovery_slot_t *slot = find_slot(domain, &view->locator);
	int ret = !slot || !slot->present ? -ENODEV
		: slot->publication.generation != view->generation
			|| slot->incarnation != view->incarnation ? -ESTALE : 0;
	ranked_spinlock_release(&domain->lock, flags);
	operation_leave(&view->operation_state);
	return ret;
}

int device_discovery_snapshot_revalidate(device_discovery_domain_t *domain,
		const device_discovery_locator_t *locator, uint64_t generation,
		uint64_t incarnation, uint64_t topology_generation,
		const device_discovery_private_binding_t *private_binding) {
	if(!domain || !locator || !private_binding) return -EINVAL;
	irq_flags_t flags = ranked_spinlock_acquire(&domain->lock);
	device_discovery_slot_t *slot = find_slot(domain, locator);
	int ret;
	if(!domain->live) ret = -EPERM;
	else if(!slot || !slot->present) ret = -ENODEV;
	else if(slot->publication.generation != generation
			|| slot->incarnation != incarnation
			|| slot->publication.topology_generation != topology_generation
			|| memcmp(&slot->publication.private_binding, private_binding,
				sizeof(*private_binding)) != 0)
		ret = -ESTALE;
	else ret = 0;
	ranked_spinlock_release(&domain->lock, flags);
	return ret;
}
