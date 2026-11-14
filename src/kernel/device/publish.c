#include <kernel/device_publish.h>

#include <drv/pci.h>

#include <kernel/device_discovery_object.h>
#include <kernel/panic.h>
#include <kernel/user_copy.h>
#include <utils/memutils.h>

static int resource_detail_decode(
		const zero_experimental_device_publish_resource_t *source,
		device_discovery_resource_t *destination) {
	if(source->flags != 0 || source->policy_flags != 0) return -EINVAL;
	destination->key = source->key;
	destination->length = source->length;
	destination->operation_rights = source->operation_rights;
	destination->minimum_granularity = source->minimum_granularity;
	destination->policy0 = source->policy0;
	destination->policy1 = source->policy1;
	destination->type = source->type;
	destination->flags = 0;
	destination->policy_flags = 0;
	/* P3b has no published resource epoch yet; one boot-owned revision. */
	destination->resource_epoch = 1;
	switch(source->type) {
	case DEVICE_DISCOVERY_RESOURCE_PIO:
		if(source->detail2 > UINT32_MAX
				|| source->detail3 != 0 || source->detail4 != 0)
			return -EINVAL;
		destination->detail.pio.base = source->detail0;
		destination->detail.pio.length = source->detail1;
		destination->detail.pio.width_mask = (uint32_t)source->detail2;
		break;
	case DEVICE_DISCOVERY_RESOURCE_MMIO:
		if(source->detail4 != 0) return -EINVAL;
		destination->detail.mmio.physical_base = source->detail0;
		destination->detail.mmio.length = source->detail1;
		destination->detail.mmio.page_granularity = source->detail2;
		destination->detail.mmio.cache_policy = source->detail3;
		break;
	case DEVICE_DISCOVERY_RESOURCE_IRQ:
		if(source->detail0 > UINT32_MAX || source->detail1 > UINT32_MAX
				|| source->detail2 > UINT32_MAX || source->detail4 != 0)
			return -EINVAL;
		destination->detail.irq.route_kind = (uint32_t)source->detail0;
		destination->detail.irq.source = (uint32_t)source->detail1;
		destination->detail.irq.trigger = (uint32_t)source->detail2;
		destination->detail.irq.polarity = source->detail3;
		break;
	default:
		return -ENOTSUP;
	}
	return 0;
}

int device_publish_request_decode(
		const zero_experimental_device_publish_request_t *request,
		device_discovery_publication_t *publication) {
	if(!request || !publication) return -EINVAL;
	if(request->size != sizeof(*request)
			|| request->epoch != ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH
			|| request->reserved0 != 0)
		return -EINVAL;
	if(request->property_count > ZERO_EXPERIMENTAL_DEVICE_PUBLISH_MAX_PROPERTIES
			|| request->resource_count
				> ZERO_EXPERIMENTAL_DEVICE_PUBLISH_MAX_RESOURCES)
		return -E2BIG;
	if(request->flags & ~ZERO_EXPERIMENTAL_DEVICE_FLAG_MASK)
		return -EINVAL;
	if(request->locator.reserved0 != 0 || request->locator.reserved1 != 0
			|| request->locator.reserved2 != 0
			|| request->locator.reserved3 != 0
			|| request->locator.pci_reserved != 0)
		return -EINVAL;
	if(request->locator.kind != DEVICE_DISCOVERY_LOCATOR_FIRMWARE_DEVICE
			&& request->locator.kind
				!= DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION)
		return -ENOTSUP;
	if(request->locator.kind == DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION
			&& (request->locator.firmware_hid != 0
				|| request->locator.firmware_uid != 0
				|| request->locator.firmware_flags != 0
				|| request->locator.device > 31
				|| request->locator.function > 7
				|| request->resource_count != 0))
		return -EINVAL;
	if(request->class_identity.low == 0 && request->class_identity.high == 0)
		return -EINVAL;

	memset(publication, 0, sizeof(*publication));
	publication->flags = request->flags;
	publication->class_identity = request->class_identity;
	publication->locator.kind = request->locator.kind;
	publication->locator.segment = request->locator.segment;
	publication->locator.bus = request->locator.bus;
	publication->locator.device = request->locator.device;
	publication->locator.function = request->locator.function;
	publication->locator.vendor_id = request->locator.vendor_id;
	publication->locator.device_id = request->locator.device_id;
	publication->locator.revision = request->locator.revision;
	publication->locator.class_code = request->locator.class_code;
	publication->locator.subclass = request->locator.subclass;
	publication->locator.prog_if = request->locator.prog_if;
	publication->locator.firmware_hid = request->locator.firmware_hid;
	publication->locator.firmware_uid = request->locator.firmware_uid;
	publication->locator.firmware_flags = request->locator.firmware_flags;
	publication->property_count = request->property_count;
	publication->resource_count = request->resource_count;
	for(uint16_t i = 0; i < request->property_count; i++) {
		if(request->properties[i].reserved != 0) return -EINVAL;
		publication->properties[i].namespace_id
			= request->properties[i].namespace_id;
		publication->properties[i].key = request->properties[i].key;
		publication->properties[i].value = request->properties[i].value;
	}
	for(uint16_t i = 0; i < request->resource_count; i++) {
		int ret = resource_detail_decode(&request->resources[i],
			&publication->resources[i]);
		if(ret != 0) return ret;
	}
	return 0;
}

static int pci_publication_add_bars(device_discovery_publication_t *publication) {
	if(!publication
			|| publication->locator.kind
				!= DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION)
		return 0;
	pci_function_location_t location = {
		.segment = publication->locator.segment,
		.bus = publication->locator.bus,
		.device = publication->locator.device,
		.function = publication->locator.function,
	};
	pci_function_fact_t fact;
	if(pci_function_current_fact(&location, &fact) != 0) {
		/*
		 * PUBLISH 是 discovery authority 的提交点；Kernel 自己建立一次
		 * 有界 PCI fact 视图，不依赖 root 的 ECAM 枚举结果。
		 */
		if(pci_enumerate_mcfg() < 0
				|| pci_function_current_fact(&location, &fact) != 0)
			return 0;
	}
	pci_function_identity_t identity = pci_function_identity_from_fact(&fact);
	uint16_t count = publication->resource_count;
	for(uint8_t bar = 0; bar < 6; bar++) {
		pci_bar_info_t info;
		/* sizing failure或空 BAR: 0-length fallback，不发布该 BAR。 */
		if(!pci_function_query_bar_info(&identity, bar, &info))
			continue;
		if((info.flags & PCI_BAR_INFO_IO) || info.size == 0
				|| info.addr == 0 || (info.addr & 4095))
			continue;
		/* 租约按页粒度仲裁；BAR 实际长度向上取整到页，避免小 BAR 被拒绝。 */
		uint64_t length = ((uint64_t)info.size + 4095) & ~UINT64_C(4095);
		if(length == 0) continue;
		if(info.addr > UINTPTR_MAX - (size_t)info.size)
			continue;
		if(count >= DEVICE_DISCOVERY_MAX_RESOURCES) return -E2BIG;
		publication->resources[count++] = (device_discovery_resource_t) {
			.key = UINT64_C(0x100) + bar,
			.length = length,
			.operation_rights = ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP,
			.minimum_granularity = 4096,
			.resource_epoch = 1,
			.policy0 = 4096,
			.policy1 = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
			.type = DEVICE_DISCOVERY_RESOURCE_MMIO,
			.detail.mmio = {
				.physical_base = (uint64_t)info.addr,
				.length = length,
				.page_granularity = 4096,
				.cache_policy = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
			},
		};
	}
	publication->resource_count = count;
	return 0;
}

int64_t device_publish_syscall(process_t *process, cap_handle_t catalog_handle,
		uintptr_t user_request) {
	if(!process || !user_request) return -EINVAL;
	zero_experimental_device_publish_request_t request;
	int ret = copy_from_user(&request, (const void *)user_request,
		sizeof(request));
	if(ret != 0) return ret;
	device_discovery_publication_t publication;
	ret = device_publish_request_decode(&request, &publication);
	if(ret != 0) return ret;
	kobject_t *catalog_object = NULL;
	ret = capability_lookup(&process->capabilities, catalog_handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_PUBLISH, &catalog_object);
	if(ret != 0) return ret;
	device_discovery_catalog_object_t *catalog = container_of(catalog_object,
		device_discovery_catalog_object_t, object);
	ret = pci_publication_add_bars(&publication);
	if(ret != 0) {
		kobject_put(catalog_object);
		return ret;
	}
	ret = device_discovery_catalog_object_publish_checked(catalog,
		&publication, request.expected_generation);
	kobject_put(catalog_object);
	return ret;
}
