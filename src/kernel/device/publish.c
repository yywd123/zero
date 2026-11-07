#include <kernel/device_publish.h>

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
	if(request->locator.kind != DEVICE_DISCOVERY_LOCATOR_LEGACY_IO
			&& request->locator.kind
				!= DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION)
		return -ENOTSUP;
	if(request->locator.kind == DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION
			&& (request->locator.legacy_base != 0
				|| request->locator.legacy_length != 0
				|| request->locator.device > 31
				|| request->locator.function > 7))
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
	publication->locator.legacy_base = request->locator.legacy_base;
	publication->locator.legacy_length = request->locator.legacy_length;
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
	ret = device_discovery_catalog_object_publish_checked(catalog,
		&publication, request.expected_generation);
	kobject_put(catalog_object);
	return ret;
}
