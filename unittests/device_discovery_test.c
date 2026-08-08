#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <kernel/device_discovery_capability.h>
#include <kernel/device_claim.h>
#include <kernel/device_test_backend.h>
#include <kernel/physical_resource_registry.h>
#include <kernel/device_catalog_bootstrap.h>
#include <kernel/device_claim_authority.h>
#include <kernel/external_vector.h>
#include <kernel/user_copy.h>
#include <kernel/user_output_transaction.h>
#include <kernel/wait_operation.h>
#include <kernel/device_claim_profile.h>
#include <kernel/device_claim_manifest.h>
#include <kernel/device_claim_profile_backend.h>
#include <kernel/device_discovery.h>

#include "test.h"

static zero_experimental_device_identity_t discovery_identity(uint64_t value) {
	return (zero_experimental_device_identity_t) {
		.low = value,
		.high = value ^ UINT64_C(0xa5a55a5af0f00f0f),
	};
}

static bool discovery_fail_next_capability_allocate;

static void *discovery_capability_allocate(size_t size) {
	if(discovery_fail_next_capability_allocate) {
		discovery_fail_next_capability_allocate = false;
		return NULL;
	}
	return calloc(1, size);
}

static void discovery_capability_free(void *allocation) {
	free(allocation);
}

static void discovery_capability_lock(void) {
}

static void discovery_capability_unlock(void) {
}

static void discovery_dummy_release(kobject_t *object) {
	(void)object;
}

static bool discovery_fail_next_copy_to;
static int discovery_output_prepare_error;
static bool discovery_stop_capability_installs_on_output_prepare;
static bool discovery_user_range_active;
static capability_table_t *discovery_publish_table;
static bool discovery_publish_saw_reserved;
static uint32_t discovery_mmio_maps;
static uint32_t discovery_mmio_unmaps;
static int discovery_mmio_map_error;
static uint32_t discovery_pio_reads;
static uint32_t discovery_pio_writes;
static uint32_t discovery_claim_prepare_calls;
static uint32_t discovery_irq_registers;
static uint32_t discovery_irq_unregisters;
static uint32_t discovery_irq_masks;
static uint32_t discovery_irq_unmasks;
static intr_handler_t discovery_irq_handler;
static void *discovery_irq_data;
static int discovery_irq_register_fail_once;
static int discovery_irq_unregister_fail_once;
static int discovery_irq_mask_fail_once;
static int discovery_irq_unmask_fail_once;
static uint8_t discovery_irq_vector;
static void (*discovery_pio_interleave)(bool write);
static void (*discovery_mmio_interleave)(void);
static void (*discovery_irq_unmask_interleave)(void);

static int discovery_copy_from(void *destination, const void *source,
		size_t size) {
	if((uintptr_t)source < 4096) return -EFAULT;
	memcpy(destination, source, size);
	return 0;
}

static int discovery_copy_to(void *destination, const void *source,
		size_t size) {
	if(discovery_fail_next_copy_to) {
		discovery_fail_next_copy_to = false;
		return -EFAULT;
	}
	if((uintptr_t)destination < 4096) return -EFAULT;
	memcpy(destination, source, size);
	return 0;
}

static int discovery_user_range_stabilize(address_space_t *address_space,
		uintptr_t vaddr, size_t size, uint32_t access,
		address_space_user_range_reservation_t *reservation) {
	if(!address_space || !reservation || vaddr < 4096 || size == 0
			|| access != USER_ACCESS_WRITE)
		return -EFAULT;
	reservation->address_space = address_space;
	reservation->vaddr = vaddr;
	reservation->size = size;
	reservation->active = true;
	discovery_user_range_active = true;
	return 0;
}

static void discovery_user_range_release(
		address_space_user_range_reservation_t *reservation) {
	discovery_user_range_active = false;
	reservation->active = false;
	reservation->address_space = NULL;
}

static int discovery_output_prepare(user_output_transaction_t *transaction,
		address_space_t *address_space, uintptr_t user_address, size_t size) {
	if(discovery_output_prepare_error) {
		int ret = discovery_output_prepare_error;
		discovery_output_prepare_error = 0;
		return ret;
	}
	if(!transaction || !address_space || user_address < 4096 || size == 0)
		return -EFAULT;
	transaction->pages[0] = (user_output_transaction_page_t) {
		.kernel_address = user_address,
		.offset = 0,
		.length = size,
	};
	transaction->page_count = 1;
	discovery_user_range_active = true;
	if(discovery_stop_capability_installs_on_output_prepare) {
		discovery_stop_capability_installs_on_output_prepare = false;
		capability_table_stop_accepting(&address_space->owner->capabilities);
	}
	return 0;
}

static void discovery_output_publish_span(user_output_transaction_t *transaction,
		size_t offset, const void *source, size_t size) {
	if(discovery_publish_table && offset == 0
			&& size == ZERO_EXPERIMENTAL_DEVICE_SCAN_NEXT_DESCRIPTOR_SIZE) {
		zero_experimental_device_scan_next_descriptor_t descriptor;
		memcpy(&descriptor, source, sizeof(descriptor));
		uint32_t slot = cap_handle_slot(descriptor.view_handle);
		capability_leaf_t *leaf = discovery_publish_table->leaves[
			slot >> CAP_TABLE_LEAF_BITS];
		capability_entry_t *entry = leaf
			? &leaf->entries[slot & (CAP_TABLE_LEAF_ENTRIES - 1)] : NULL;
		discovery_publish_saw_reserved = entry
			&& entry->state == CAP_SLOT_RESERVED
			&& entry->generation
				== cap_handle_generation(descriptor.view_handle);
	}
	memcpy((void *)(transaction->pages[0].kernel_address + offset), source, size);
}

static void discovery_output_release(user_output_transaction_t *transaction) {
	(void)transaction;
	discovery_user_range_active = false;
}

static int discovery_map_physical(address_space_t *space, uintptr_t vaddr,
		uintptr_t paddr, size_t length, bool writable) {
	(void)space;
	(void)vaddr;
	(void)paddr;
	(void)length;
	(void)writable;
	discovery_mmio_maps++;
	if(discovery_mmio_map_error) {
		int ret = discovery_mmio_map_error;
		discovery_mmio_map_error = 0;
		return ret;
	}
	if(discovery_mmio_interleave) discovery_mmio_interleave();
	return 0;
}

static int discovery_unmap_physical(address_space_t *space, uintptr_t vaddr,
		size_t length) {
	(void)space;
	(void)vaddr;
	(void)length;
	discovery_mmio_unmaps++;
	return 0;
}

static int discovery_pio_read(uint16_t port, uint32_t width,
		uint32_t *out_value) {
	if(width != 1 || (port != 0x2f8 && port != 0x2fa && port != 0x2fd))
		return -EINVAL;
	if(port == 0x2f8) discovery_pio_reads++;
	*out_value = port == 0x2f8 ? 0x5a : 0;
	return 0;
}

static int discovery_pio_write(uint16_t port, uint32_t width, uint32_t value) {
	if(width != 1) return -EINVAL;
	if(port == 0x2f8 && value == 0xa5) discovery_pio_writes++;
	else if(port == 0x2fb && value == 0x03) {}
	else if(!((port == 0x2f9 || port == 0x2fc) && value == 0)
			&& !(port == 0x2fa && value == 0x07)) return -EINVAL;
	return 0;
}

static int discovery_irq_route(uint8_t isa_irq, uintptr_t *ctrl_data,
		uint32_t *gsi) {
	if(isa_irq != 3) return -EINVAL;
	*ctrl_data = 7;
	*gsi = 3;
	return 0;
}

static int discovery_irq_register(uint8_t vector, intr_handler_t handler,
		void *data, struct irq_controller *controller, uintptr_t ctrl_data) {
	(void)vector;
	(void)handler;
	(void)data;
	(void)controller;
	if(ctrl_data != 7) return -EINVAL;
	discovery_irq_registers++;
	discovery_irq_vector = vector;
	if(discovery_irq_register_fail_once) {
		int error = discovery_irq_register_fail_once;
		discovery_irq_register_fail_once = 0;
		return error;
	}
	discovery_irq_handler = handler;
	discovery_irq_data = data;
	return 0;
}

static int discovery_irq_unregister(uint8_t vector, intr_handler_t handler,
		void *data) {
	(void)vector;
	(void)handler;
	(void)data;
	discovery_irq_unregisters++;
	if(discovery_irq_unregister_fail_once) {
		int error = discovery_irq_unregister_fail_once;
		discovery_irq_unregister_fail_once = 0;
		return error;
	}
	discovery_irq_handler = NULL;
	discovery_irq_data = NULL;
	return 0;
}

static int discovery_irq_mask(uint8_t vector, intr_handler_t handler,
		void *data) {
	(void)vector;
	(void)handler;
	(void)data;
	discovery_irq_masks++;
	if(discovery_irq_mask_fail_once) {
		int error = discovery_irq_mask_fail_once;
		discovery_irq_mask_fail_once = 0;
		return error;
	}
	return 0;
}

static int discovery_irq_unmask(uint8_t vector, intr_handler_t handler,
		void *data) {
	(void)vector;
	(void)handler;
	(void)data;
	discovery_irq_unmasks++;
	if(discovery_irq_unmask_interleave) discovery_irq_unmask_interleave();
	if(discovery_irq_unmask_fail_once) {
		int error = discovery_irq_unmask_fail_once;
		discovery_irq_unmask_fail_once = 0;
		return error;
	}
	return 0;
}

static void discovery_pio_operation(bool write) {
	if(discovery_pio_interleave) discovery_pio_interleave(write);
}

static void discovery_claim_prepare(uint32_t backend_kind) {
	(void)backend_kind;
	discovery_claim_prepare_calls++;
}

static int discovery_positive_publish(void *context, int status,
		cap_handle_t view_handle) {
	(void)context;
	(void)status;
	(void)view_handle;
	return 1;
}

static device_discovery_publication_t vga_publication(uint64_t generation);

static device_discovery_publication_t com2_publication(uint64_t generation) {
	device_discovery_publication_t publication = {
		.identity = discovery_identity(1),
		.class_identity = {
			.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW,
			.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH,
		},
		.generation = generation,
		.flags = 3,
		.resource_count = 2,
	};
	publication.resources[0] = (device_discovery_resource_t) {
		.key = 11,
		.length = 8,
		.operation_rights = ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK,
		.minimum_granularity = 1,
		.resource_epoch = generation,
		.policy0 = ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK,
		.type = DEVICE_DISCOVERY_RESOURCE_PIO,
		.detail.pio = {
			.base = 0x2f8,
			.length = 8,
			.width_mask = ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK,
		},
	};
	publication.resources[1] = (device_discovery_resource_t) {
		.key = 12,
		.length = 1,
		.operation_rights = ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK,
		.minimum_granularity = 1,
		.resource_epoch = generation,
		.policy0 = ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE,
		.type = DEVICE_DISCOVERY_RESOURCE_IRQ,
		.detail.irq = {
			.route_kind = ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI,
			.source = 3,
			.trigger = ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL,
			.polarity = ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH,
		},
	};
	publication.property_count = 1;
	publication.properties[0] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE,
		.value = ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2,
	};
	return publication;
}

static const zero_experimental_device_record_header_t *record_at(
		const device_discovery_view_t *view, uint32_t index) {
	uint32_t cursor = 0;
	while(cursor < view->record_bytes) {
		const zero_experimental_device_record_header_t *header
			= (const void *)(view->records + cursor);
		if(index == 0) return header;
		cursor += (header->size + 7U) & ~7U;
		index--;
	}
	return NULL;
}

static bool discovery_privileged_details_test(void) {
	device_discovery_domain_t domain;
	device_discovery_domain_init(&domain);
	device_discovery_publication_t com2 = com2_publication(1);
	device_discovery_publication_t vga = vga_publication(1);
	TEST_CHECK(device_discovery_publish(&domain, &com2) == 0);
	TEST_CHECK(device_discovery_publish(&domain, &vga) == 0);

	device_discovery_scan_t ordinary_scan;
	device_discovery_scan_t privileged_scan;
	TEST_CHECK(device_discovery_scan_open(&domain, false, &ordinary_scan) == 0);
	TEST_CHECK(device_discovery_scan_open(&domain, true, &privileged_scan) == 0);
	device_discovery_view_t ordinary_com2;
	device_discovery_view_t ordinary_vga;
	device_discovery_view_t privileged_com2;
	device_discovery_view_t privileged_vga;
	TEST_CHECK(device_discovery_scan_next(&ordinary_scan, &ordinary_com2) == 1);
	TEST_CHECK(device_discovery_scan_next(&ordinary_scan, &ordinary_vga) == 1);
	TEST_CHECK(device_discovery_scan_next(&privileged_scan, &privileged_com2) == 1);
	TEST_CHECK(device_discovery_scan_next(&privileged_scan, &privileged_vga) == 1);

	const zero_experimental_device_record_header_t *header;
	header = record_at(&ordinary_com2, 0);
	TEST_CHECK(header && header->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY);
	header = record_at(&ordinary_com2, 1);
	TEST_CHECK(header && header->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_PROPERTY && header->size == 36);
	const zero_experimental_device_property_u32_record_t *property
		= (const void *)header;
	TEST_CHECK(property->namespace_id
		== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM);
	TEST_CHECK(property->key
		== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE);
	TEST_CHECK(property->value == ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2
		&& property->stream_padding == 0);
	header = record_at(&ordinary_com2, 2);
	TEST_CHECK(header && header->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_VIEW_RESOURCE);
	header = record_at(&ordinary_com2, 3);
	TEST_CHECK(header && header->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_VIEW_RESOURCE);
	TEST_CHECK(record_at(&ordinary_com2, 4) == NULL);
	TEST_CHECK(record_at(&ordinary_vga, 4) == NULL);

	header = record_at(&privileged_com2, 3);
	TEST_CHECK(header && header->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL);
	TEST_CHECK(header->flags == (ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
		| ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL));
	const zero_experimental_device_pio_detail_record_t *pio
		= (const void *)header;
	TEST_CHECK(pio->resource_key == 11 && pio->base == 0x2f8
		&& pio->length == 8
		&& pio->width_mask == ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK);
	header = record_at(&privileged_com2, 5);
	TEST_CHECK(header && header->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL);
	const zero_experimental_device_irq_detail_record_t *irq
		= (const void *)header;
	TEST_CHECK(irq->resource_key == 12
		&& irq->route_kind == ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI
		&& irq->source == 3
		&& irq->trigger == ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL
		&& irq->polarity == ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH);
	TEST_CHECK(record_at(&privileged_com2, 6) == NULL);
	header = record_at(&privileged_vga, 4);
	TEST_CHECK(header && header->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_MMIO_DETAIL);
	const zero_experimental_device_mmio_detail_record_t *mmio
		= (const void *)header;
	TEST_CHECK(mmio->resource_key == 21
		&& mmio->physical_base == UINT64_C(0x100000000)
		&& mmio->length == 4096 && mmio->page_granularity == 4096
		&& mmio->cache_policy == ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC);

	device_discovery_domain_kill(&domain);
	TEST_CHECK(!device_discovery_domain_release(&domain));
	TEST_CHECK(!device_discovery_domain_release(&domain));
	TEST_CHECK(domain.implementation_refs == 7);
	device_discovery_scan_close(&ordinary_scan);
	device_discovery_scan_close(&privileged_scan);
	device_discovery_view_close(&ordinary_com2);
	device_discovery_view_close(&ordinary_vga);
	device_discovery_view_close(&privileged_com2);
	device_discovery_view_close(&privileged_vga);
	TEST_CHECK(domain.implementation_refs == 1
		&& device_discovery_domain_release(&domain));
	return true;
}

static bool discovery_publication_validation_test(void) {
	device_discovery_domain_t domain;
	device_discovery_domain_init(&domain);
	device_discovery_publication_t publication = com2_publication(1);
	publication.properties[0].key = UINT32_MAX;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == -ENOTSUP);
	TEST_CHECK(domain.next_publication_ticket == 0
		&& domain.topology_generation == 0);
	publication = com2_publication(1);
	publication.resources[0].detail.pio.length++;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == -ENOTSUP);
	publication = com2_publication(1);
	publication.resources[1].detail.irq.trigger = UINT32_MAX;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == -ENOTSUP);
	publication = com2_publication(1);
	publication.resources[1].key = 10;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == -EINVAL);
	publication = com2_publication(1);
	publication.resources[1].key = publication.resources[0].key;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == -EEXIST);
	publication = com2_publication(1);
	publication.private_binding.flags = DEVICE_DISCOVERY_PRIVATE_PCI_BINDING;
	publication.private_binding.device = 4;
	publication.private_binding.requester_id = 0x21;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == -EINVAL);
	publication.private_binding.requester_id = 0x20;
	publication.private_binding.reserved32 = 1;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == -EINVAL);
	publication.private_binding.reserved32 = 0;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == 0);
	publication.generation = 2;
	publication.private_binding.flags |=
		DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON;
	publication.private_binding.group_member_count = 1;
	publication.private_binding.group_generation = 7;
	TEST_CHECK(device_discovery_publish(&domain, &publication) == 0);
	TEST_CHECK(domain.next_publication_ticket == 2
		&& domain.topology_generation == 2);
	device_discovery_domain_kill(&domain);
	TEST_CHECK(device_discovery_domain_release(&domain));
	return true;
}

static bool discovery_close_gate_test(void) {
	device_discovery_domain_t domain;
	device_discovery_domain_init(&domain);
	device_discovery_scan_t scan;
	TEST_CHECK(device_discovery_scan_open(&domain, false, &scan) == 0);
	atomic_fetch_add(&scan.operation_state, 1, ATOMIC_ACQUIRE);
	TEST_CHECK(!device_discovery_scan_close(&scan));
	TEST_CHECK(domain.implementation_refs == 2 && scan.domain == &domain);
	atomic_sub_fetch(&scan.operation_state, 1, ATOMIC_RELEASE);
	TEST_CHECK(device_discovery_scan_close(&scan));
	TEST_CHECK(domain.implementation_refs == 1 && scan.domain == NULL);
	device_discovery_domain_kill(&domain);
	TEST_CHECK(device_discovery_domain_release(&domain));
	TEST_CHECK(device_discovery_scan_close(&scan));
	return true;
}

static uint32_t capability_record_count(process_t *process,
		cap_handle_t view_handle, uint16_t target_type) {
	uint32_t cursor = 0;
	uint32_t count = 0;
	for(;;) {
		uint8_t record[sizeof(zero_experimental_device_view_resource_record_t)];
		int ret = device_discovery_view_capability_describe(process,
			view_handle, cursor, record, sizeof(record), 0);
		if(ret == 0) return count;
		if(ret < 0) return UINT32_MAX;
		const zero_experimental_device_record_header_t *header
			= (const void *)record;
		if(header->type == target_type) count++;
		cursor += (header->size + 7U) & ~7U;
	}
}

static bool discovery_capability_adapter_test(void) {
	const capability_test_backend_t backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const user_copy_test_backend_t user_copy_backend = {
		.copy_from = discovery_copy_from,
		.copy_to = discovery_copy_to,
	};
	const address_space_test_user_range_backend_t user_range_backend = {
		.stabilize = discovery_user_range_stabilize,
		.release = discovery_user_range_release,
	};
	const user_output_transaction_test_backend_t output_backend = {
		.prepare = discovery_output_prepare,
		.publish_span = discovery_output_publish_span,
		.release = discovery_output_release,
	};
	capability_set_test_backend(&backend);
	user_copy_set_test_backend(&user_copy_backend);
	address_space_set_test_user_range_backend(&user_range_backend);
	user_output_transaction_set_test_backend(&output_backend);
	process_t process = {0};
	process.address_space.owner = &process;
	capability_table_init(&process.capabilities, 16);
	device_discovery_catalog_object_t *catalog = NULL;
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	device_discovery_publication_t com2 = com2_publication(1);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &com2) == 0);

	cap_handle_t ordinary_catalog;
	cap_handle_t rejected;
	TEST_CHECK(device_discovery_catalog_capability_install(&process, catalog,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_SCAN | CAP_RIGHT_CLOSE,
		&ordinary_catalog) == 0);
	TEST_CHECK(device_discovery_catalog_capability_install(&process, catalog,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK, &rejected) == -EALREADY);
	device_discovery_catalog_object_put(catalog);

	cap_handle_t ordinary_scan;
	TEST_CHECK(device_discovery_catalog_capability_scan(&process,
		ordinary_catalog, &ordinary_scan) == 0);

	cap_handle_t ordinary_view;
	TEST_CHECK(device_discovery_scan_capability_next(&process, ordinary_scan,
		&ordinary_view) == 1);
	TEST_CHECK(capability_record_count(&process, ordinary_view,
		ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL) == 0);
	TEST_CHECK(capability_record_count(&process, ordinary_view,
		ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL) == 0);
	TEST_CHECK(device_discovery_view_capability_revalidate(&process,
		ordinary_view) == 0);
	TEST_CHECK(capability_close(&process.capabilities, ordinary_catalog) == 0);
	TEST_CHECK(device_discovery_view_capability_revalidate(&process,
		ordinary_view) == -EPERM);
	TEST_CHECK(capability_record_count(&process, ordinary_view,
		ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY) == 1);
	TEST_CHECK(device_discovery_scan_capability_next(&process, ordinary_scan,
		&rejected) == -EPERM);

	TEST_CHECK(capability_close(&process.capabilities, ordinary_view) == 0);
	TEST_CHECK(capability_close(&process.capabilities, ordinary_scan) == 0);

	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	com2 = com2_publication(1);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &com2) == 0);
	cap_handle_t privileged_catalog;
	TEST_CHECK(device_discovery_catalog_capability_install(&process, catalog,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK,
		&privileged_catalog) == 0);
	device_discovery_catalog_object_put(catalog);
	cap_handle_t privileged_scan;
	TEST_CHECK(device_discovery_catalog_capability_scan(&process,
		privileged_catalog, &privileged_scan) == 0);
	cap_handle_t privileged_view;
	TEST_CHECK(device_discovery_scan_capability_next(&process, privileged_scan,
		&privileged_view) == 1);
	TEST_CHECK(capability_record_count(&process, privileged_view,
		ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL) == 1);
	TEST_CHECK(capability_record_count(&process, privileged_view,
		ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL) == 1);
	capability_table_stop_accepting(&process.capabilities);
	cap_handle_t end_view = UINT64_MAX;
	TEST_CHECK(device_discovery_scan_capability_next(&process, privileged_scan,
		&end_view) == 0 && end_view == CAP_HANDLE_INVALID);
	TEST_CHECK(capability_close(&process.capabilities, privileged_catalog) == 0);
	TEST_CHECK(capability_close(&process.capabilities, privileged_view) == 0);
	TEST_CHECK(capability_close(&process.capabilities, privileged_scan) == 0);
	capability_table_destroy(&process.capabilities);

	capability_table_init(&process.capabilities, 3);
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	com2 = com2_publication(1);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &com2) == 0);
	TEST_CHECK(device_discovery_catalog_capability_install(&process, catalog,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK,
		&privileged_catalog) == 0);
	device_discovery_catalog_object_put(catalog);
	TEST_CHECK(device_discovery_catalog_capability_scan(&process,
		privileged_catalog, &privileged_scan) == 0);
	kobject_t filler;
	kobject_init(&filler, KOBJECT_TYPE_WAIT_TOKEN, discovery_dummy_release);
	cap_handle_t filler_handle;
	TEST_CHECK(capability_install(&process.capabilities, &filler,
		CAP_RIGHT_CLOSE, 0, &filler_handle) == 0);
	end_view = UINT64_MAX;
	TEST_CHECK(device_discovery_scan_capability_next(&process, privileged_scan,
		&end_view) == -EDQUOT && end_view == CAP_HANDLE_INVALID);
	TEST_CHECK(capability_close(&process.capabilities, filler_handle) == 0);
	TEST_CHECK(device_discovery_scan_capability_next(&process, privileged_scan,
		&end_view) == 1 && end_view != CAP_HANDLE_INVALID);
	TEST_CHECK(capability_record_count(&process, end_view,
		ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY) == 1);
	TEST_CHECK(capability_close(&process.capabilities, end_view) == 0);
	TEST_CHECK(capability_close(&process.capabilities, privileged_catalog) == 0);
	TEST_CHECK(capability_close(&process.capabilities, privileged_scan) == 0);
	kobject_put(&filler);
	capability_table_destroy(&process.capabilities);

	capability_table_init(&process.capabilities, 8);
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	com2 = com2_publication(1);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &com2) == 0);
	TEST_CHECK(device_discovery_catalog_capability_install(&process, catalog,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK,
		&privileged_catalog) == 0);
	device_discovery_catalog_object_put(catalog);
	int64_t scan_result = device_discovery_catalog_scan_syscall(&process,
		privileged_catalog);
	TEST_CHECK(scan_result > 0);
	privileged_scan = (cap_handle_t)scan_result;
	uint32_t syscall_occupied_before = process.capabilities.occupied;
	TEST_CHECK(device_discovery_scan_capability_next_publish(&process,
		privileged_scan, discovery_positive_publish, NULL) == -EIO);
	TEST_CHECK(process.capabilities.occupied == syscall_occupied_before);
	zero_experimental_device_scan_next_descriptor_t descriptor = {
		.size = ZERO_EXPERIMENTAL_DEVICE_SCAN_NEXT_DESCRIPTOR_SIZE,
		.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
	};
	zero_experimental_device_scan_next_descriptor_t invalid = descriptor;
	invalid.epoch++;
	TEST_CHECK(device_discovery_scan_next_syscall(&process, privileged_scan,
		(uintptr_t)&invalid) == -EPROTONOSUPPORT);
	invalid = descriptor;
	invalid.flags = 1;
	TEST_CHECK(device_discovery_scan_next_syscall(&process, privileged_scan,
		(uintptr_t)&invalid) == -EINVAL);
	invalid = descriptor;
	invalid.view_handle = 1;
	TEST_CHECK(device_discovery_scan_next_syscall(&process, privileged_scan,
		(uintptr_t)&invalid) == -EINVAL);
	TEST_CHECK(device_discovery_scan_next_syscall(&process, privileged_scan,
		(uintptr_t)&descriptor + 1) == -EINVAL);
	uint32_t occupied_before = process.capabilities.occupied;
	for(uint32_t failure = 0; failure < 2; failure++) {
		discovery_output_prepare_error = failure == 0 ? -EPERM : -E2BIG;
		TEST_CHECK(device_discovery_scan_next_syscall(&process, privileged_scan,
			(uintptr_t)&descriptor) == -EFAULT);
		TEST_CHECK(process.capabilities.occupied == occupied_before
			&& descriptor.view_handle == CAP_HANDLE_INVALID
			&& !discovery_user_range_active);
	}
	discovery_publish_table = &process.capabilities;
	discovery_publish_saw_reserved = false;
	TEST_CHECK(device_discovery_scan_next_syscall(&process, privileged_scan,
		(uintptr_t)&descriptor) == ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM);
	TEST_CHECK(descriptor.view_handle != CAP_HANDLE_INVALID
		&& discovery_publish_saw_reserved);
	discovery_publish_table = NULL;
	privileged_view = descriptor.view_handle;
	TEST_CHECK(device_discovery_view_describe_syscall(&process, privileged_view,
		0, 1, 0, 0) == 72);
	TEST_CHECK(device_discovery_view_describe_syscall(&process, privileged_view,
		0, 1, 71, 0) == -EMSGSIZE);
	TEST_CHECK(device_discovery_view_describe_syscall(&process, privileged_view,
		0, 1, 72, 0) == -EFAULT);
	uint8_t summary[72];
	TEST_CHECK(device_discovery_view_describe_syscall(&process, privileged_view,
		0, (uintptr_t)summary, sizeof(summary), 0) == 72);
	zero_experimental_device_record_header_t summary_header;
	memcpy(&summary_header, summary, sizeof(summary_header));
	TEST_CHECK(summary_header.type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY);
	TEST_CHECK(capability_close(&process.capabilities, privileged_catalog) == 0);
	TEST_CHECK(device_discovery_view_revalidate_syscall(&process,
		privileged_view) == -EPERM);
	TEST_CHECK(capability_close(&process.capabilities, privileged_view) == 0);
	TEST_CHECK(capability_close(&process.capabilities, privileged_scan) == 0);
	capability_table_destroy(&process.capabilities);

	memset(&process, 0, sizeof(process));
	process.address_space.owner = &process;
	capability_table_init(&process.capabilities, 8);
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	com2 = com2_publication(1);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &com2) == 0);
	TEST_CHECK(device_discovery_catalog_capability_install(&process, catalog,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK,
		&privileged_catalog) == 0);
	device_discovery_catalog_object_put(catalog);
	scan_result = device_discovery_catalog_scan_syscall(&process,
		privileged_catalog);
	TEST_CHECK(scan_result > 0);
	privileged_scan = (cap_handle_t)scan_result;
	descriptor = (zero_experimental_device_scan_next_descriptor_t) {
		.size = ZERO_EXPERIMENTAL_DEVICE_SCAN_NEXT_DESCRIPTOR_SIZE,
		.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
	};
	zero_experimental_device_scan_next_descriptor_t descriptor_before
		= descriptor;
	occupied_before = process.capabilities.occupied;
	discovery_stop_capability_installs_on_output_prepare = true;
	TEST_CHECK(device_discovery_scan_next_syscall(&process, privileged_scan,
		(uintptr_t)&descriptor) == -EPIPE);
	TEST_CHECK(memcmp(&descriptor, &descriptor_before, sizeof(descriptor)) == 0
		&& process.capabilities.occupied == occupied_before
		&& !discovery_user_range_active);
	capability_table_destroy(&process.capabilities);
	address_space_set_test_user_range_backend(NULL);
	user_output_transaction_set_test_backend(NULL);
	user_copy_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	return true;
}

typedef struct claim_profile_fixture {
	zero_experimental_device_profile_header_record_t header;
	zero_experimental_device_profile_resource_request_record_t resources[2];
} claim_profile_fixture_t;

static claim_profile_fixture_t claim_profile_valid(void) {
	claim_profile_fixture_t profile = {
		.header = {
			.header = {
				.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(profile.header),
			},
			.request_identity = { .low = 0x101, .high = 0x202 },
			.resource_request_count = 2,
			.manager_control_install_tag = 100,
			.target_bundle_install_tag = 200,
		},
	};
	profile.resources[0] = (zero_experimental_device_profile_resource_request_record_t) {
		.header = {
			.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(profile.resources[0]),
		},
		.view_resource_key = 11,
		.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO,
		.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
		.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK,
		.requested_length = 8,
		.type_request_word0 = ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK,
		.output_install_tag = 300,
	};
	profile.resources[1] = (zero_experimental_device_profile_resource_request_record_t) {
		.header = {
			.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(profile.resources[1]),
		},
		.view_resource_key = 12,
		.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ,
		.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
		.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK,
		.requested_length = 1,
		.type_request_word0
			= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE,
		.output_install_tag = 400,
	};
	return profile;
}

static struct {
	zero_experimental_device_profile_header_record_t header;
	zero_experimental_device_profile_resource_request_record_t resource;
} claim_profile_vga(void) {
	return (typeof(claim_profile_vga())) {
		.header = {
			.header = {
				.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(zero_experimental_device_profile_header_record_t),
			},
			.request_identity = { .low = 0x303, .high = 0x404 },
			.resource_request_count = 1,
			.manager_control_install_tag = 410,
			.target_bundle_install_tag = 210,
		},
		.resource = {
			.header = {
				.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(zero_experimental_device_profile_resource_request_record_t),
			},
			.view_resource_key = 21,
			.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO,
			.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
			.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP,
			.requested_length = 4096,
			.type_request_word0 = 4096,
			.type_request_word1 = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
			.output_install_tag = 310,
		},
	};
}

static uint32_t manifest_record_count(const device_claim_manifest_plan_t *plan) {
	uint32_t count = 0;
	for(uint32_t cursor = 0; cursor < plan->record_bytes;) {
		const zero_experimental_device_record_header_t *header
			= (const void *)(plan->records + cursor);
		cursor += (header->size + 7U) & ~7U;
		count++;
	}
	return count;
}

static bool device_claim_manifest_test(void) {
	device_discovery_domain_t domain;
	device_discovery_domain_init(&domain);
	device_discovery_publication_t com2 = com2_publication(1);
	device_discovery_publication_t vga = vga_publication(1);
	TEST_CHECK(device_discovery_publish(&domain, &com2) == 0);
	TEST_CHECK(device_discovery_publish(&domain, &vga) == 0);
	device_discovery_scan_t privileged;
	TEST_CHECK(device_discovery_scan_open(&domain, true, &privileged) == 0);
	device_discovery_view_t com2_view;
	device_discovery_view_t vga_view;
	TEST_CHECK(device_discovery_scan_next(&privileged, &com2_view) == 1);
	TEST_CHECK(device_discovery_scan_next(&privileged, &vga_view) == 1);
	claim_profile_fixture_t com2_fixture = claim_profile_valid();
	device_claim_profile_snapshot_t com2_profile;
	TEST_CHECK(device_claim_profile_parse(&com2_fixture, sizeof(com2_fixture),
		&com2_profile) == 0);
	zero_experimental_device_identity_t proposal = { .low = 1, .high = 2 };
	zero_experimental_device_identity_t manifest = { .low = 3, .high = 4 };
	device_claim_manifest_plan_t plan;
	TEST_CHECK(device_claim_manifest_build(&com2_view, &com2_profile, &proposal,
		&manifest, 77, 1000, &plan) == 0);
	TEST_CHECK(plan.record_bytes == 696 && manifest_record_count(&plan) == 10);
	const zero_experimental_device_proposal_summary_record_t *summary
		= (const void *)plan.records;
	TEST_CHECK(summary->resource_count == 2
		&& summary->output_install_count == 4
		&& summary->total_record_count == 10);
	const zero_experimental_device_proposal_resource_record_t *first_resource
		= (const void *)(plan.records + 128 + 56);
	TEST_CHECK(first_resource->resource_key == 1
		&& first_resource->resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO);
	const zero_experimental_device_record_header_t *first_detail
		= (const void *)((const uint8_t *)first_resource + sizeof(*first_resource));
	TEST_CHECK(first_detail->type
		== ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_PIO_DETAIL);
	claim_profile_fixture_t offset_fixture = claim_profile_valid();
	offset_fixture.resources[0].requested_offset = 2;
	offset_fixture.resources[0].requested_length = 4;
	TEST_CHECK(device_claim_profile_parse(&offset_fixture, sizeof(offset_fixture),
		&com2_profile) == 0);
	TEST_CHECK(device_claim_manifest_build(&com2_view, &com2_profile, &proposal,
		&manifest, 77, 1000, &plan) == 0);
	first_resource = (const void *)(plan.records + 128 + 56);
	const zero_experimental_device_pio_detail_record_t *offset_detail
		= (const void *)((const uint8_t *)first_resource + sizeof(*first_resource));
	TEST_CHECK(first_resource->granted_offset == 2
		&& first_resource->granted_length == 4
		&& offset_detail->base == 0x2fa && offset_detail->length == 4);
	for(uint16_t i = 1; i < plan.install_count; i++)
		TEST_CHECK(plan.installs[i - 1].tag < plan.installs[i].tag);

	typeof(claim_profile_vga()) vga_fixture = claim_profile_vga();
	device_claim_profile_snapshot_t vga_profile;
	TEST_CHECK(device_claim_profile_parse(&vga_fixture, sizeof(vga_fixture),
		&vga_profile) == 0);
	TEST_CHECK(device_claim_manifest_build(&vga_view, &vga_profile, &proposal,
		&manifest, 88, 2000, &plan) == 0);
	TEST_CHECK(plan.record_bytes == 504 && manifest_record_count(&plan) == 7);

	device_discovery_domain_t ahci_domain;
	device_discovery_domain_init(&ahci_domain);
	device_discovery_publication_t ahci;
	device_claim_profile_ahci_test_publication(UINT64_C(0x20000000), &ahci);
	device_claim_backend_kind_t kind;
	TEST_CHECK(device_claim_profile_select(&ahci, &kind) == 0
		&& kind == DEVICE_CLAIM_BACKEND_Q35_ICH9_AHCI_D2);
	device_discovery_publication_t invalid_ahci = ahci;
	invalid_ahci.private_binding.requester_id++;
	TEST_CHECK(device_claim_profile_select(&invalid_ahci, &kind) == -ENOTSUP);
	invalid_ahci = ahci;
	invalid_ahci.private_binding.flags
		= DEVICE_DISCOVERY_PRIVATE_PCI_BINDING;
	invalid_ahci.private_binding.group_member_count = 0;
	invalid_ahci.private_binding.group_generation = 0;
	TEST_CHECK(device_claim_profile_select(&invalid_ahci, &kind) == -ENOTSUP);
	invalid_ahci = ahci;
	invalid_ahci.properties[4].value = 0;
	TEST_CHECK(device_claim_profile_select(&invalid_ahci, &kind) == -ENOTSUP);
	invalid_ahci = ahci;
	invalid_ahci.resources[0].length = 8192;
	invalid_ahci.resources[0].detail.mmio.length = 8192;
	TEST_CHECK(device_claim_profile_select(&invalid_ahci, &kind) == -ENOTSUP);
	TEST_CHECK(device_discovery_publish(&ahci_domain, &ahci) == 0);
	device_discovery_scan_t ahci_scan;
	device_discovery_view_t ahci_view;
	TEST_CHECK(device_discovery_scan_open(&ahci_domain, true, &ahci_scan) == 0);
	TEST_CHECK(device_discovery_scan_next(&ahci_scan, &ahci_view) == 1);
	typeof(claim_profile_vga()) ahci_fixture = claim_profile_vga();
	ahci_fixture.resource.view_resource_key = 31;
	device_claim_profile_snapshot_t ahci_profile;
	TEST_CHECK(device_claim_profile_parse(&ahci_fixture, sizeof(ahci_fixture),
		&ahci_profile) == 0);
	TEST_CHECK(device_claim_manifest_build(&ahci_view, &ahci_profile, &proposal,
		&manifest, 99, 3000, &plan) == 0);
	TEST_CHECK(plan.member.group_generation == ahci.private_binding.group_generation
		&& plan.member.device_generation == ahci.generation
		&& plan.private_binding.requester_id == 0x20);
	device_discovery_view_close(&ahci_view);
	device_discovery_scan_close(&ahci_scan);
	device_discovery_domain_kill(&ahci_domain);
	TEST_CHECK(device_discovery_domain_release(&ahci_domain));

	device_discovery_scan_t ordinary;
	TEST_CHECK(device_discovery_scan_open(&domain, false, &ordinary) == 0);
	device_discovery_view_t ordinary_com2;
	TEST_CHECK(device_discovery_scan_next(&ordinary, &ordinary_com2) == 1);
	TEST_CHECK(device_claim_manifest_build(&ordinary_com2, &com2_profile,
		&proposal, &manifest, 77, 1000, &plan) == -EPERM);
	device_discovery_domain_kill(&domain);
	device_discovery_view_close(&ordinary_com2);
	device_discovery_scan_close(&ordinary);
	device_discovery_view_close(&com2_view);
	device_discovery_view_close(&vga_view);
	device_discovery_scan_close(&privileged);
	TEST_CHECK(device_discovery_domain_release(&domain));
	return true;
}

static bool device_claim_profile_test(void) {
	claim_profile_fixture_t fixture = claim_profile_valid();
	device_claim_profile_snapshot_t snapshot;
	TEST_CHECK(device_claim_profile_parse(&fixture, sizeof(fixture), &snapshot)
		== 0);
	TEST_CHECK(snapshot.resource_count == 2
		&& snapshot.canonical_bytes == sizeof(fixture)
		&& memcmp(snapshot.canonical, &fixture, sizeof(fixture)) == 0);
	claim_profile_fixture_t invalid = fixture;
	invalid.header.header.type = UINT16_MAX;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -ENOTSUP);
	invalid = fixture;
	invalid.resources[0].requirement
		= ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_OPTIONAL;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -ENOTSUP);
	invalid = fixture;
	invalid.resources[1].view_resource_key = 11;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -EINVAL);
	invalid = fixture;
	invalid.resources[1].view_resource_key = 10;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -EINVAL);
	invalid = fixture;
	invalid.resources[1].output_install_tag
		= invalid.resources[0].output_install_tag;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -EINVAL);
	invalid = fixture;
	invalid.resources[0].requested_offset = UINT64_MAX;
	invalid.resources[0].requested_length = 2;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -EINVAL);
	invalid = fixture;
	invalid.header.resource_request_count = 1;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -EINVAL);
	invalid = fixture;
	invalid.resources[0].expected_resource_type = UINT16_MAX;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -ENOTSUP);
	invalid = fixture;
	invalid.resources[0].requested_operation_rights = UINT64_MAX;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -ENOTSUP);
	invalid = fixture;
	invalid.resources[0].type_request_word1 = 1;
	TEST_CHECK(device_claim_profile_parse(&invalid, sizeof(invalid), &snapshot)
		== -ENOTSUP);
	TEST_CHECK(device_claim_profile_parse((uint8_t *)&fixture + 1,
		sizeof(fixture) - 1, &snapshot) == -EINVAL);
	return true;
}

static bool device_claim_transaction_test(void) {
	const capability_test_backend_t backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	capability_set_test_backend(&backend);
	device_discovery_catalog_object_t *catalog = NULL;
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	claim_profile_fixture_t fixture = claim_profile_valid();
	device_claim_profile_snapshot_t profile;
	TEST_CHECK(device_claim_profile_parse(&fixture, sizeof(fixture), &profile)
		== 0);
	device_claim_transaction_t *transaction = NULL;
	TEST_CHECK(device_claim_transaction_create(catalog, &profile, 77, 1000,
		&transaction) == 0);
	device_claim_transaction_t *duplicate = NULL;
	TEST_CHECK(device_claim_transaction_create(catalog, &profile, 77, 1000,
		&duplicate) == -EEXIST);
	device_claim_proposal_object_t *proposal = NULL;
	device_claim_receipt_object_t *receipt = NULL;
	TEST_CHECK(device_claim_transaction_create_objects(transaction, &proposal,
		&receipt) == 0);
	zero_experimental_device_proposal_summary_record_t summary = {
		.header = {
			.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_SUMMARY,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(summary),
		},
		.request_identity = profile.request_identity,
		.proposal_identity = transaction->proposal_identity,
		.manifest_identity = transaction->manifest_identity,
		.receipt_handle = 22,
		.target_process_identity = 77,
		.expiry_ns = 1000,
		.total_record_count = 1,
	};
	TEST_CHECK(device_claim_transaction_publish_prepared(transaction, 11, 22,
		&summary, sizeof(summary)) == 0);
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(device_claim_receipt_read(receipt, &status) == 0);
	TEST_CHECK(status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_PREPARED
		&& status.state_sequence == 1 && status.prepared_proposal_handle == 11
		&& status.claim_identity.low == 0 && status.claim_identity.high == 0
		&& transaction->reserved_claim_identity.low != 0);
	TEST_CHECK(device_claim_receipt_forget(receipt) == -EAGAIN);
	device_claim_receipt_object_t *opened = NULL;
	TEST_CHECK(device_claim_receipt_open(catalog, &profile.request_identity,
		&opened) == 0);
	uint8_t proposal_bytes[sizeof(summary)];
	TEST_CHECK(device_claim_proposal_describe(proposal, 0, NULL, 0, 0)
		== sizeof(summary));
	TEST_CHECK(device_claim_proposal_describe(proposal, 0, proposal_bytes,
		sizeof(proposal_bytes), 0) == sizeof(summary));
	TEST_CHECK(memcmp(proposal_bytes, &summary, sizeof(summary)) == 0);
	TEST_CHECK(device_claim_transaction_abort(transaction, ECANCELED, 1234));
	TEST_CHECK(device_claim_receipt_read(opened, &status) == 0);
	TEST_CHECK(status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED
		&& status.state_sequence == 2 && status.prepared_proposal_handle == 0
		&& status.commit_errno == ECANCELED
		&& status.terminal_timestamp_ns == 1234);
	TEST_CHECK(device_claim_receipt_forget(receipt) == 0);
	device_claim_receipt_object_t *missing = NULL;
	TEST_CHECK(device_claim_receipt_open(catalog, &profile.request_identity,
		&missing) == -ENOENT);
	TEST_CHECK(device_claim_receipt_read(opened, &status) == 0
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED);
	device_claim_receipt_object_put(opened);
	device_claim_receipt_object_put(receipt);
	device_claim_proposal_object_put(proposal);
	device_claim_transaction_put(transaction);
	device_discovery_catalog_object_put(catalog);
	capability_set_test_backend(NULL);
	return true;
}

static bool device_claim_publication_test(void) {
	const capability_test_backend_t backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	capability_set_test_backend(&backend);
	capability_table_t manager;
	capability_table_t owner;
	capability_table_init(&manager, 16);
	capability_table_init(&owner, 16);
	device_discovery_catalog_object_t *catalog = NULL;
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	claim_profile_fixture_t fixture = claim_profile_valid();
	device_claim_profile_snapshot_t profile;
	TEST_CHECK(device_claim_profile_parse(&fixture, sizeof(fixture), &profile)
		== 0);
	device_claim_transaction_t *transaction = NULL;
	TEST_CHECK(device_claim_transaction_create(catalog, &profile, 77, 1000,
		&transaction) == 0);
	device_claim_proposal_object_t *proposal = NULL;
	device_claim_receipt_object_t *receipt = NULL;
	TEST_CHECK(device_claim_transaction_create_objects(transaction, &proposal,
		&receipt) == 0);
	zero_experimental_device_proposal_summary_record_t summary = {
		.header = {
			.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_SUMMARY,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(summary),
		},
		.request_identity = profile.request_identity,
		.proposal_identity = transaction->proposal_identity,
		.manifest_identity = transaction->manifest_identity,
		.target_process_identity = 77,
		.expiry_ns = 1000,
		.total_record_count = 1,
	};
	cap_handle_t proposal_handle;
	cap_handle_t receipt_handle;
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(device_claim_capability_publish(&manager, &owner, transaction,
		proposal, receipt, &summary, sizeof(summary), &proposal_handle,
		&receipt_handle, futures) == 0);
	device_claim_proposal_object_put(proposal);
	device_claim_receipt_object_put(receipt);
	kobject_t *base = NULL;
	TEST_CHECK(capability_lookup(&manager, proposal_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
		ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_DESCRIBE, &base) == 0);
	kobject_put(base);
	base = NULL;
	TEST_CHECK(capability_lookup(&manager, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) == 0);
	device_claim_receipt_object_t *published_receipt = container_of(base,
		device_claim_receipt_object_t, object);
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(device_claim_receipt_read(published_receipt, &status) == 0
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_PREPARED
		&& status.prepared_proposal_handle == proposal_handle);
	kobject_put(base);
	TEST_CHECK(capability_lookup(&manager, futures[0],
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT, CAP_RIGHT_CLOSE, &base) == -EAGAIN);
	TEST_CHECK(capability_lookup(&owner, futures[1],
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT, CAP_RIGHT_CLOSE, &base) == -EAGAIN);
	capability_table_destroy(&owner);
	base = NULL;
	TEST_CHECK(capability_lookup(&manager, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) == 0);
	published_receipt = container_of(base, device_claim_receipt_object_t, object);
	TEST_CHECK(device_claim_receipt_read(published_receipt, &status) == 0
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED);
	kobject_put(base);
	TEST_CHECK(capability_close(&manager, proposal_handle) == 0);
	base = NULL;
	TEST_CHECK(capability_lookup(&manager, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) == 0);
	published_receipt = container_of(base, device_claim_receipt_object_t, object);
	TEST_CHECK(device_claim_receipt_read(published_receipt, &status) == 0
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED
		&& status.commit_errno == ECANCELED);
	TEST_CHECK(device_claim_receipt_forget(published_receipt) == 0);
	kobject_put(base);
	TEST_CHECK(capability_lookup(&manager, futures[0],
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT, CAP_RIGHT_CLOSE, &base)
		== -ECANCELED);
	TEST_CHECK(capability_close(&manager, receipt_handle) == 0);
	capability_table_destroy(&manager);
	device_claim_transaction_put(transaction);
	device_discovery_catalog_object_put(catalog);
	capability_set_test_backend(NULL);
	return true;
}

static bool device_claim_vga_commit_test(void) {
	const capability_test_backend_t backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	capability_set_test_backend(&backend);
	const user_copy_test_backend_t user_copy_backend = {
		.copy_from = discovery_copy_from,
		.copy_to = discovery_copy_to,
	};
	const device_test_backend_t synthetic_backend = {
		.map_physical = discovery_map_physical,
		.unmap_physical = discovery_unmap_physical,
	};
	user_copy_set_test_backend(&user_copy_backend);
	device_test_backend_set(&synthetic_backend);
	discovery_mmio_maps = 0;
	discovery_mmio_unmaps = 0;
	physical_resource_registry_test_reset();
	process_t manager = {0};
	process_t target = {0};
	capability_table_init(&manager.capabilities, 16);
	capability_table_init(&target.capabilities, 16);
	kobject_init(&target.object, KOBJECT_TYPE_PROCESS, discovery_dummy_release);
	lifetime_anchor_init(&target.lifetime_anchor, &target.object);
	ranked_spinlock_init(&target.state_lock, LOCK_RANK_PROCESS_STATE,
		"test.target.state");
	process_state_store(&target, PROCESS_INERT);
	target.address_space.identity = 77;
	atomic_store(&target.address_space.state, ADDRESS_SPACE_ACTIVE,
		ATOMIC_RELEASE);
	list_init(&target.address_space.mappings);
	device_discovery_catalog_object_t *catalog = NULL;
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	device_discovery_publication_t vga = vga_publication(1);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &vga) == 0);
	device_discovery_scan_object_t *scan = NULL;
	TEST_CHECK(device_discovery_scan_object_create(catalog, true, &scan) == 0);
	device_discovery_view_object_t *view = NULL;
	TEST_CHECK(device_discovery_view_object_create_empty(scan, &view) == 0);
	TEST_CHECK(device_discovery_scan_object_fill_view(scan, view) == 1);
	TEST_CHECK(device_discovery_scan_object_finish_view(scan, true) == 0);
	typeof(claim_profile_vga()) fixture = claim_profile_vga();
	device_claim_profile_snapshot_t profile;
	TEST_CHECK(device_claim_profile_parse(&fixture, sizeof(fixture), &profile)
		== 0);
	device_claim_transaction_t *transaction = NULL;
	TEST_CHECK(device_claim_transaction_create(catalog, &profile,
		target.address_space.identity, 1000, &transaction) == 0);
	TEST_CHECK(kobject_try_get(&target.object));
	transaction->target_process = &target;
	TEST_CHECK(device_claim_manifest_build(&view->view, &profile,
		&transaction->proposal_identity, &transaction->manifest_identity,
		target.address_space.identity, 1000, &transaction->manifest) == 0);
	device_claim_proposal_object_t *proposal = NULL;
	device_claim_receipt_object_t *receipt = NULL;
	TEST_CHECK(device_claim_transaction_create_objects(transaction, &proposal,
		&receipt) == 0);
	cap_handle_t proposal_handle;
	cap_handle_t receipt_handle;
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(device_claim_capability_publish(&manager.capabilities,
		&target.capabilities, transaction, proposal, receipt,
		transaction->manifest.records, transaction->manifest.record_bytes,
		&proposal_handle, &receipt_handle, futures) == 0);
	device_claim_proposal_object_put(proposal);
	device_claim_receipt_object_put(receipt);
	physical_resource_identity_t registry_identity = { .bytes = {1} };
	const zero_experimental_device_mmio_detail_record_t *detail
		= &transaction->manifest.resources[0].detail.mmio;
	TEST_CHECK(physical_resource_registry_publish(
		&(physical_resource_publication_t) {
			.device_identity = registry_identity,
			.device_generation = 1,
			.resource_identity = 901,
			.physical_base = detail->physical_base,
			.length = detail->length,
			.page_granularity = detail->page_granularity,
			.cache_policy = detail->cache_policy,
			.flags = PHYSICAL_RESOURCE_FLAG_TEST_ONLY
				| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE,
		}) == 0);
	TEST_CHECK(device_claim_commit_at(&manager, proposal_handle, 10) == 0);
	kobject_t *base = NULL;
	TEST_CHECK(capability_lookup(&manager.capabilities, proposal_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
		ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_COMMIT, &base) == -ESTALE);
	TEST_CHECK(capability_lookup(&manager.capabilities, futures[0],
		KOBJECT_TYPE_DEVICE_CLAIM_CONTROL,
		ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_REVOKE, &base) == 0);
	kobject_put(base);
	TEST_CHECK(capability_lookup(&target.capabilities, futures[1],
		KOBJECT_TYPE_DEVICE_RESOURCE_BUNDLE,
		ZERO_EXPERIMENTAL_DEVICE_BUNDLE_RIGHT_DESCRIBE, &base) == 0);
	kobject_put(base);
	TEST_CHECK(capability_lookup(&target.capabilities, futures[2],
		KOBJECT_TYPE_DEVICE_CLAIM_MMIO_RESOURCE,
		ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP, &base) == 0);
	kobject_put(base);
	zero_experimental_device_mmio_map_request_t map_request = {
		.size = ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_REQUEST_SIZE,
		.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		.resource_offset = 0,
		.length = 4096,
		.target_virtual_address = ZERO_USER_VADDR_MIN + 0x200000,
		.request_identity = { .low = 9, .high = 10 },
		.protections = ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_READ
			| ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_WRITE,
		.mapping_flags = ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_FIXED_NOREPLACE,
	};
	int64_t mapping_handle = device_claim_mmio_map_syscall(&target, futures[2],
		(uintptr_t)&map_request);
	TEST_CHECK(mapping_handle > 0 && discovery_mmio_maps == 1);
	TEST_CHECK(device_claim_mmio_map_syscall(&target, futures[2],
		(uintptr_t)&map_request) == mapping_handle && discovery_mmio_maps == 1);
	zero_experimental_device_mmio_map_request_t conflicting = map_request;
	conflicting.target_virtual_address += 4096;
	TEST_CHECK(device_claim_mmio_map_syscall(&target, futures[2],
		(uintptr_t)&conflicting) == -EEXIST && discovery_mmio_maps == 1);
	TEST_CHECK(device_claim_mmio_unmap_syscall(&target,
		(cap_handle_t)mapping_handle) == 0 && discovery_mmio_unmaps == 1);
	map_request.request_identity.low++;
	map_request.target_virtual_address += 4096;
	mapping_handle = device_claim_mmio_map_syscall(&target, futures[2],
		(uintptr_t)&map_request);
	TEST_CHECK(mapping_handle > 0 && discovery_mmio_maps == 2);
	TEST_CHECK(capability_close(&target.capabilities,
		(cap_handle_t)mapping_handle) == 0 && discovery_mmio_unmaps == 2);
	TEST_CHECK(capability_lookup(&manager.capabilities, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) == 0);
	device_claim_receipt_object_t *published_receipt = container_of(base,
		device_claim_receipt_object_t, object);
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(device_claim_receipt_read(published_receipt, &status) == 0
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED
		&& status.claim_identity.low != 0);
	kobject_put(base);
	TEST_CHECK(capability_close(&manager.capabilities, futures[0]) == 0);
	TEST_CHECK(capability_lookup(&manager.capabilities, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) == 0);
	published_receipt = container_of(base, device_claim_receipt_object_t, object);
	TEST_CHECK(device_claim_receipt_read(published_receipt, &status) == 0
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	TEST_CHECK(device_claim_receipt_forget(published_receipt) == 0);
	kobject_put(base);
	TEST_CHECK(capability_close(&manager.capabilities, receipt_handle) == 0);
	capability_table_destroy(&manager.capabilities);
	capability_table_destroy(&target.capabilities);
	device_claim_transaction_put(transaction);
	device_discovery_view_object_put(view);
	device_discovery_scan_object_put(scan);
	device_discovery_catalog_object_put(catalog);
	kobject_put(&target.object);
	physical_resource_registry_test_reset();
	device_test_backend_set(NULL);
	user_copy_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	return true;
}

static bool device_claim_com2_commit_test(void) {
	const capability_test_backend_t backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const device_test_backend_t synthetic_backend = {
		.pio_read = discovery_pio_read,
		.pio_write = discovery_pio_write,
		.pio_operation = discovery_pio_operation,
		.irq_route = discovery_irq_route,
		.irq_register_masked = discovery_irq_register,
		.irq_unregister = discovery_irq_unregister,
		.irq_mask = discovery_irq_mask,
		.irq_unmask = discovery_irq_unmask,
	};
	capability_set_test_backend(&backend);
	const user_copy_test_backend_t user_copy_backend = {
		.copy_from = discovery_copy_from,
		.copy_to = discovery_copy_to,
	};
	user_copy_set_test_backend(&user_copy_backend);
	device_test_backend_set(&synthetic_backend);
	discovery_pio_reads = discovery_pio_writes = 0;
	discovery_irq_registers = discovery_irq_unregisters = 0;
	discovery_irq_masks = discovery_irq_unmasks = 0;
	discovery_irq_handler = NULL;
	discovery_irq_data = NULL;
	process_t manager = {0};
	process_t target = {0};
	capability_table_init(&manager.capabilities, 16);
	capability_table_init(&target.capabilities, 16);
	kobject_init(&target.object, KOBJECT_TYPE_PROCESS, discovery_dummy_release);
	lifetime_anchor_init(&target.lifetime_anchor, &target.object);
	ranked_spinlock_init(&target.state_lock, LOCK_RANK_PROCESS_STATE,
		"test.com2.target.state");
	process_state_store(&target, PROCESS_INERT);
	target.address_space.identity = 88;
	device_discovery_catalog_object_t *catalog = NULL;
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	device_discovery_publication_t com2 = com2_publication(1);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &com2) == 0);
	device_discovery_scan_object_t *scan = NULL;
	TEST_CHECK(device_discovery_scan_object_create(catalog, true, &scan) == 0);
	device_discovery_view_object_t *view = NULL;
	TEST_CHECK(device_discovery_view_object_create_empty(scan, &view) == 0);
	TEST_CHECK(device_discovery_scan_object_fill_view(scan, view) == 1);
	TEST_CHECK(device_discovery_scan_object_finish_view(scan, true) == 0);
	claim_profile_fixture_t fixture = claim_profile_valid();
	device_claim_profile_snapshot_t profile;
	TEST_CHECK(device_claim_profile_parse(&fixture, sizeof(fixture), &profile)
		== 0);
	device_claim_transaction_t *transaction = NULL;
	TEST_CHECK(device_claim_transaction_create(catalog, &profile,
		target.address_space.identity, 1000, &transaction) == 0);
	TEST_CHECK(kobject_try_get(&target.object));
	transaction->target_process = &target;
	TEST_CHECK(device_claim_manifest_build(&view->view, &profile,
		&transaction->proposal_identity, &transaction->manifest_identity,
		target.address_space.identity, 1000, &transaction->manifest) == 0);
	device_claim_proposal_object_t *proposal = NULL;
	device_claim_receipt_object_t *receipt = NULL;
	TEST_CHECK(device_claim_transaction_create_objects(transaction, &proposal,
		&receipt) == 0);
	cap_handle_t proposal_handle, receipt_handle;
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(device_claim_capability_publish(&manager.capabilities,
		&target.capabilities, transaction, proposal, receipt,
		transaction->manifest.records, transaction->manifest.record_bytes,
		&proposal_handle, &receipt_handle, futures) == 0);
	device_claim_proposal_object_put(proposal);
	device_claim_receipt_object_put(receipt);
	TEST_CHECK(device_claim_commit_at(&manager, proposal_handle, 10) == 0);
	TEST_CHECK(discovery_irq_registers == 1);
	kobject_t *wait_receipt_base = NULL;
	TEST_CHECK(capability_lookup(&manager.capabilities, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE,
		&wait_receipt_base) == 0);
	zero_experimental_device_receipt_status_record_t wait_status;
	TEST_CHECK(device_claim_receipt_read(container_of(wait_receipt_base,
		device_claim_receipt_object_t, object), &wait_status) == 0);
	kobject_put(wait_receipt_base);
	TEST_CHECK(device_claim_state_wait_syscall(&manager, receipt_handle,
		wait_status.state_sequence - 1, 0, 0,
		ZERO_EXPERIMENTAL_DEVICE_STATE_WAIT_NONBLOCK) == 0);
	TEST_CHECK(device_claim_state_wait_syscall(&manager, receipt_handle,
		wait_status.state_sequence, 0, 0,
		ZERO_EXPERIMENTAL_DEVICE_STATE_WAIT_NONBLOCK) == -EAGAIN);
	TEST_CHECK(device_claim_state_wait_syscall(&manager, futures[0],
		wait_status.state_sequence, 0, 0,
		ZERO_EXPERIMENTAL_DEVICE_STATE_WAIT_NONBLOCK) == -EAGAIN);
	TEST_CHECK(device_claim_pio_read_syscall(&target, futures[2], 0, 1) == 0x5a
		&& discovery_pio_reads == 1);
	TEST_CHECK(device_claim_pio_write_syscall(&target, futures[2], 0, 1, 0xa5)
		== 0 && discovery_pio_writes == 1);
	TEST_CHECK(device_claim_irq_arm_syscall(&target, futures[3]) == 0);
	zero_experimental_device_irq_wait_request_t wait_request = {
		.size = ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_REQUEST_SIZE,
		.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		.flags = ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_NONBLOCK,
	};
	TEST_CHECK(device_claim_irq_wait_syscall(&target, futures[3],
		(uintptr_t)&wait_request) == -EAGAIN);
	TEST_CHECK(discovery_irq_handler != NULL);
	(void)discovery_irq_handler(NULL, discovery_irq_data);
	TEST_CHECK(discovery_irq_masks == 1 && discovery_irq_unmasks == 1);
	TEST_CHECK(device_claim_irq_wait_syscall(&target, futures[3],
		(uintptr_t)&wait_request) == 0);
	zero_experimental_device_irq_delivery_t delivery;
	TEST_CHECK(device_claim_irq_delivery_read_syscall(&target, futures[3],
		(uintptr_t)&delivery, sizeof(delivery), 0) == sizeof(delivery));
	TEST_CHECK(delivery.delivery_sequence == 1
		&& delivery.delivery_identity.low != 0
		&& delivery.delivery_identity.high != 0);
	TEST_CHECK(device_claim_irq_ack_syscall(&target, futures[3],
		delivery.delivery_identity.low, delivery.delivery_identity.high,
		ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_KEEP_MASKED) == 0);
	TEST_CHECK(device_claim_irq_delivery_read_syscall(&target, futures[3],
		(uintptr_t)&delivery, sizeof(delivery), 0) == -EAGAIN);
	TEST_CHECK(device_claim_irq_arm_syscall(&target, futures[3]) == 0);
	TEST_CHECK(capability_close(&target.capabilities, futures[3]) == 0);
	TEST_CHECK(device_claim_control_revoke_syscall(&manager, futures[0], 9, 0)
		== 0);
	TEST_CHECK(discovery_irq_unregisters == 1);
	TEST_CHECK(device_claim_pio_read_syscall(&target, futures[2], 0, 1)
		== -EKEYREVOKED);
	kobject_t *receipt_base = NULL;
	TEST_CHECK(capability_lookup(&manager.capabilities, receipt_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_FORGET, &receipt_base) == 0);
	TEST_CHECK(device_claim_receipt_forget(container_of(receipt_base,
		device_claim_receipt_object_t, object)) == 0);
	kobject_put(receipt_base);
	TEST_CHECK(capability_close(&manager.capabilities, receipt_handle) == 0);
	capability_table_destroy(&manager.capabilities);
	capability_table_destroy(&target.capabilities);
	device_claim_transaction_put(transaction);
	device_discovery_view_object_put(view);
	device_discovery_scan_object_put(scan);
	device_discovery_catalog_object_put(catalog);
	kobject_put(&target.object);
	device_test_backend_set(NULL);
	user_copy_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	return true;
}

typedef struct active_claim_fixture {
	resource_account_t account;
	process_t manager;
	process_t target;
	device_discovery_catalog_object_t *catalog;
	device_discovery_scan_object_t *scan;
	device_discovery_view_object_t *view;
	device_claim_transaction_t *transaction;
	cap_handle_t proposal;
	cap_handle_t receipt;
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
} active_claim_fixture_t;

static void active_claim_account_release(resource_account_t *account) {
	(void)account;
}

static void active_claim_process_init(process_t *process, uint64_t identity,
		const char *lock_name) {
	memset(process, 0, sizeof(*process));
	capability_table_init(&process->capabilities, 24);
	kobject_init(&process->object, KOBJECT_TYPE_PROCESS, discovery_dummy_release);
	lifetime_anchor_init(&process->lifetime_anchor, &process->object);
	ranked_spinlock_init(&process->state_lock, LOCK_RANK_PROCESS_STATE, lock_name);
	process_state_store(process, PROCESS_INERT);
	process->address_space.identity = identity;
	atomic_store(&process->address_space.state, ADDRESS_SPACE_ACTIVE,
		ATOMIC_RELEASE);
	list_init(&process->address_space.mappings);
}

static bool active_claim_prepare(active_claim_fixture_t *fixture, bool vga,
		uint64_t identity) {
	memset(fixture, 0, sizeof(*fixture));
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	TEST_CHECK(resource_account_init(&fixture->account, quotas,
		RESOURCE_CATEGORY_COUNT, active_claim_account_release) == 0);
	fixture->proposal = fixture->receipt = CAP_HANDLE_INVALID;
	active_claim_process_init(&fixture->manager, identity + 1000,
		"test.active.manager.state");
	active_claim_process_init(&fixture->target, identity,
		"test.active.target.state");
	fixture->manager.resource_account = &fixture->account;
	fixture->target.resource_account = &fixture->account;
	TEST_CHECK(device_discovery_catalog_object_create(&fixture->catalog) == 0);
	device_discovery_publication_t publication = vga
		? vga_publication(1) : com2_publication(1);
	if(!vga) publication.private_binding
		= (device_discovery_private_binding_t) {
			.group_generation = identity + 500,
			.flags = DEVICE_DISCOVERY_PRIVATE_PCI_BINDING
				| DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON,
			.requester_id = 0x20,
			.group_member_count = 1,
			.device = 4,
		};
	TEST_CHECK(device_discovery_catalog_object_publish(fixture->catalog,
		&publication) == 0);
	TEST_CHECK(device_discovery_scan_object_create(fixture->catalog, true,
		&fixture->scan) == 0);
	TEST_CHECK(device_discovery_view_object_create_empty(fixture->scan,
		&fixture->view) == 0);
	TEST_CHECK(device_discovery_scan_object_fill_view(fixture->scan,
		fixture->view) == 1);
	TEST_CHECK(device_discovery_scan_object_finish_view(fixture->scan, true) == 0);
	device_claim_profile_snapshot_t profile;
	if(vga) {
		typeof(claim_profile_vga()) request = claim_profile_vga();
		request.header.request_identity.low += identity;
		TEST_CHECK(device_claim_profile_parse(&request, sizeof(request), &profile)
			== 0);
	} else {
		claim_profile_fixture_t request = claim_profile_valid();
		request.header.request_identity.low += identity;
		TEST_CHECK(device_claim_profile_parse(&request, sizeof(request), &profile)
			== 0);
	}
	TEST_CHECK(device_claim_transaction_create(fixture->catalog, &profile,
		fixture->target.address_space.identity, 1000, &fixture->transaction) == 0);
	TEST_CHECK(kobject_try_get(&fixture->target.object));
	fixture->transaction->target_process = &fixture->target;
	TEST_CHECK(device_claim_manifest_build(&fixture->view->view, &profile,
		&fixture->transaction->proposal_identity,
		&fixture->transaction->manifest_identity,
		fixture->target.address_space.identity, 1000,
		&fixture->transaction->manifest) == 0);
	device_claim_proposal_object_t *proposal = NULL;
	device_claim_receipt_object_t *receipt = NULL;
	TEST_CHECK(device_claim_transaction_create_objects(fixture->transaction,
		&proposal, &receipt) == 0);
	TEST_CHECK(device_claim_capability_publish(&fixture->manager.capabilities,
		&fixture->target.capabilities, fixture->transaction, proposal, receipt,
		fixture->transaction->manifest.records,
		fixture->transaction->manifest.record_bytes, &fixture->proposal,
		&fixture->receipt, fixture->futures) == 0);
	device_claim_proposal_object_put(proposal);
	device_claim_receipt_object_put(receipt);
	if(vga) {
		const zero_experimental_device_mmio_detail_record_t *detail
			= &fixture->transaction->manifest.resources[0].detail.mmio;
		physical_resource_identity_t registry_identity = {0};
		memcpy(registry_identity.bytes, &identity, sizeof(identity));
		TEST_CHECK(physical_resource_registry_publish(
			&(physical_resource_publication_t) {
				.device_identity = registry_identity,
				.device_generation = 1,
				.resource_identity = identity + 900,
				.physical_base = detail->physical_base,
				.length = detail->length,
				.page_granularity = detail->page_granularity,
				.cache_policy = detail->cache_policy,
				.flags = PHYSICAL_RESOURCE_FLAG_TEST_ONLY
					| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE,
			}) == 0);
	}
	return true;
}

static void active_claim_destroy(active_claim_fixture_t *fixture) {
	capability_table_destroy(&fixture->manager.capabilities);
	capability_table_destroy(&fixture->target.capabilities);
	if(fixture->transaction) device_claim_transaction_put(fixture->transaction);
	if(fixture->view) device_discovery_view_object_put(fixture->view);
	if(fixture->scan) device_discovery_scan_object_put(fixture->scan);
	if(fixture->catalog) device_discovery_catalog_object_put(fixture->catalog);
	kobject_put(&fixture->target.object);
	kobject_put(&fixture->manager.object);
	wait_operation_reap(64);
	resource_account_release(&fixture->account);
}

static bool device_claim_commit_revalidate_test(void) {
	const capability_test_backend_t capability_backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const device_test_backend_t device_backend = {
		.pio_read = discovery_pio_read,
		.pio_write = discovery_pio_write,
		.irq_route = discovery_irq_route,
		.irq_register_masked = discovery_irq_register,
		.irq_unregister = discovery_irq_unregister,
		.irq_mask = discovery_irq_mask,
		.irq_unmask = discovery_irq_unmask,
		.claim_prepare = discovery_claim_prepare,
	};
	capability_set_test_backend(&capability_backend);
	device_test_backend_set(&device_backend);
	active_claim_fixture_t fixture;
	TEST_CHECK(active_claim_prepare(&fixture, false, 190));
	device_discovery_publication_t replacement = com2_publication(2);
	replacement.private_binding = fixture.transaction->manifest.private_binding;
	TEST_CHECK(device_discovery_catalog_object_publish(fixture.catalog,
		&replacement) == 0);
	discovery_claim_prepare_calls = 0;
	TEST_CHECK(device_claim_commit_at(&fixture.manager, fixture.proposal, 10)
		== -ESTALE);
	TEST_CHECK(discovery_claim_prepare_calls == 0);
	TEST_CHECK(capability_close(&fixture.manager.capabilities, fixture.proposal)
		== 0);
	TEST_CHECK(device_claim_receipt_forget_syscall(&fixture.manager,
		fixture.receipt) == 0);
	active_claim_destroy(&fixture);
	device_test_backend_set(NULL);
	capability_set_test_backend(NULL);
	return true;
}

static bool device_claim_singleton_exclusion_test(void) {
	const capability_test_backend_t capability_backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const device_test_backend_t device_backend = {
		.pio_read = discovery_pio_read,
		.pio_write = discovery_pio_write,
		.irq_route = discovery_irq_route,
		.irq_register_masked = discovery_irq_register,
		.irq_unregister = discovery_irq_unregister,
		.irq_mask = discovery_irq_mask,
		.irq_unmask = discovery_irq_unmask,
		.claim_prepare = discovery_claim_prepare,
	};
	capability_set_test_backend(&capability_backend);
	device_test_backend_set(&device_backend);
	active_claim_fixture_t first;
	TEST_CHECK(active_claim_prepare(&first, false, 191));
	process_t second_target;
	active_claim_process_init(&second_target, 192,
		"test.singleton.second.state");
	second_target.resource_account = &first.account;
	claim_profile_fixture_t request = claim_profile_valid();
	request.header.request_identity.low += 192;
	device_claim_profile_snapshot_t profile;
	TEST_CHECK(device_claim_profile_parse(&request, sizeof(request), &profile)
		== 0);
	device_claim_transaction_t *second = NULL;
	TEST_CHECK(device_claim_transaction_create(first.catalog, &profile,
		second_target.address_space.identity, 1000, &second) == 0);
	TEST_CHECK(kobject_try_get(&second_target.object));
	second->target_process = &second_target;
	TEST_CHECK(device_claim_manifest_build(&first.view->view, &profile,
		&second->proposal_identity, &second->manifest_identity,
		second_target.address_space.identity, 1000, &second->manifest) == 0);
	device_claim_proposal_object_t *proposal = NULL;
	device_claim_receipt_object_t *receipt = NULL;
	TEST_CHECK(device_claim_transaction_create_objects(second, &proposal,
		&receipt) == 0);
	cap_handle_t second_proposal, second_receipt;
	cap_handle_t second_futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(device_claim_capability_publish(&first.manager.capabilities,
		&second_target.capabilities, second, proposal, receipt,
		second->manifest.records, second->manifest.record_bytes,
		&second_proposal, &second_receipt, second_futures) == 0);
	device_claim_proposal_object_put(proposal);
	device_claim_receipt_object_put(receipt);
	discovery_claim_prepare_calls = 0;
	TEST_CHECK(device_claim_commit_at(&first.manager, first.proposal, 10) == 0);
	TEST_CHECK(discovery_claim_prepare_calls == 1);
	TEST_CHECK(device_claim_commit_at(&first.manager, second_proposal, 10)
		== -EBUSY);
	TEST_CHECK(discovery_claim_prepare_calls == 1);
	TEST_CHECK(device_claim_control_revoke_syscall(&first.manager,
		first.futures[0], 41, 0) == 0);
	TEST_CHECK(device_claim_receipt_forget_syscall(&first.manager,
		second_receipt) == 0);
	TEST_CHECK(device_claim_receipt_forget_syscall(&first.manager,
		first.receipt) == 0);
	capability_table_destroy(&second_target.capabilities);
	device_claim_transaction_put(second);
	kobject_put(&second_target.object);
	active_claim_destroy(&first);
	device_test_backend_set(NULL);
	capability_set_test_backend(NULL);
	return true;
}

static bool device_claim_ahci_prepare_rollback_test(void) {
	const capability_test_backend_t capability_backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const device_test_backend_t device_backend = {
		.claim_prepare = discovery_claim_prepare,
	};
	capability_set_test_backend(&capability_backend);
	device_test_backend_set(&device_backend);
	resource_account_t account;
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	TEST_CHECK(resource_account_init(&account, quotas, RESOURCE_CATEGORY_COUNT,
		active_claim_account_release) == 0);
	process_t manager;
	process_t targets[2];
	active_claim_process_init(&manager, 2190, "test.ahci.manager.state");
	manager.resource_account = &account;
	for(uint32_t i = 0; i < 2; i++) {
		active_claim_process_init(&targets[i], 2191 + i,
			"test.ahci.target.state");
		targets[i].resource_account = &account;
	}
	device_discovery_catalog_object_t *catalog = NULL;
	TEST_CHECK(device_discovery_catalog_object_create(&catalog) == 0);
	device_discovery_publication_t ahci;
	device_claim_profile_ahci_test_publication(UINT64_C(0x21000000), &ahci);
	TEST_CHECK(device_discovery_catalog_object_publish(catalog, &ahci) == 0);
	device_discovery_scan_object_t *scan = NULL;
	device_discovery_view_object_t *view = NULL;
	TEST_CHECK(device_discovery_scan_object_create(catalog, true, &scan) == 0);
	TEST_CHECK(device_discovery_view_object_create_empty(scan, &view) == 0);
	TEST_CHECK(device_discovery_scan_object_fill_view(scan, view) == 1);
	TEST_CHECK(device_discovery_scan_object_finish_view(scan, true) == 0);
	device_claim_transaction_t *transactions[2] = {0};
	cap_handle_t proposals[2];
	cap_handle_t receipts[2];
	cap_handle_t futures[2][CAP_PUBLICATION_MAX_RESERVATIONS];
	for(uint32_t i = 0; i < 2; i++) {
		typeof(claim_profile_vga()) request = claim_profile_vga();
		request.header.request_identity.low += 2200 + i;
		request.resource.view_resource_key = 31;
		device_claim_profile_snapshot_t profile;
		TEST_CHECK(device_claim_profile_parse(&request, sizeof(request), &profile)
			== 0);
		TEST_CHECK(device_claim_transaction_create(catalog, &profile,
			targets[i].address_space.identity, 1000, &transactions[i]) == 0);
		TEST_CHECK(kobject_try_get(&targets[i].object));
		transactions[i]->target_process = &targets[i];
		TEST_CHECK(device_claim_manifest_build(&view->view, &profile,
			&transactions[i]->proposal_identity,
			&transactions[i]->manifest_identity,
			targets[i].address_space.identity, 1000,
			&transactions[i]->manifest) == 0);
		device_claim_proposal_object_t *proposal = NULL;
		device_claim_receipt_object_t *receipt = NULL;
		TEST_CHECK(device_claim_transaction_create_objects(transactions[i],
			&proposal, &receipt) == 0);
		TEST_CHECK(device_claim_capability_publish(&manager.capabilities,
			&targets[i].capabilities, transactions[i], proposal, receipt,
			transactions[i]->manifest.records,
			transactions[i]->manifest.record_bytes, &proposals[i], &receipts[i],
			futures[i]) == 0);
		device_claim_proposal_object_put(proposal);
		device_claim_receipt_object_put(receipt);
	}
	discovery_claim_prepare_calls = 0;
	for(uint32_t i = 0; i < 2; i++) {
		TEST_CHECK(device_claim_commit_at(&manager, proposals[i], 10) == -ENOTSUP);
		TEST_CHECK(discovery_claim_prepare_calls == i + 1);
		kobject_t *base = NULL;
		TEST_CHECK(capability_lookup(&manager.capabilities, proposals[i],
			KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
			ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_COMMIT, &base) == -ENOTSUP);
		TEST_CHECK(capability_lookup(&manager.capabilities, receipts[i],
			KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) == 0);
		zero_experimental_device_receipt_status_record_t status;
		TEST_CHECK(device_claim_receipt_read(container_of(base,
			device_claim_receipt_object_t, object), &status) == 0
			&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED
			&& status.commit_errno == ENOTSUP
			&& status.claim_identity.low != 0);
		kobject_put(base);
		TEST_CHECK(device_claim_receipt_forget_syscall(&manager, receipts[i]) == 0);
		TEST_CHECK(capability_close(&manager.capabilities, receipts[i]) == 0);
	}
	for(uint32_t i = 0; i < 2; i++)
		capability_table_destroy(&targets[i].capabilities);
	capability_table_destroy(&manager.capabilities);
	for(uint32_t i = 0; i < 2; i++)
		device_claim_transaction_put(transactions[i]);
	device_discovery_view_object_put(view);
	device_discovery_scan_object_put(scan);
	device_discovery_catalog_object_put(catalog);
	for(uint32_t i = 0; i < 2; i++) kobject_put(&targets[i].object);
	kobject_put(&manager.object);
	wait_operation_reap(64);
	resource_account_release(&account);
	device_test_backend_set(NULL);
	capability_set_test_backend(NULL);
	return true;
}

static bool active_claim_status(active_claim_fixture_t *fixture,
		zero_experimental_device_receipt_status_record_t *status) {
	kobject_t *base = NULL;
	TEST_CHECK(capability_lookup(&fixture->manager.capabilities, fixture->receipt,
		KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) == 0);
	TEST_CHECK(device_claim_receipt_read(container_of(base,
		device_claim_receipt_object_t, object), status) == 0);
	kobject_put(base);
	return true;
}

static active_claim_fixture_t *active_interleave_fixture;
static int active_interleave_revoke;
static int active_interleave_new_operation;
static int active_interleave_second_operation;
static const zero_experimental_device_mmio_map_request_t *active_mmio_request;
static int64_t active_mmio_same_request;
static int64_t active_mmio_conflicting_request;
static uint32_t active_pio_depth;

static void active_pio_revoke_interleave(bool write) {
	active_pio_depth++;
	if(active_pio_depth == 1 && !write) {
		active_interleave_second_operation = (int)device_claim_pio_write_syscall(
			&active_interleave_fixture->target,
			active_interleave_fixture->futures[2], 0, 1, 0xa5);
	} else if(active_pio_depth == 2) {
		discovery_pio_interleave = NULL;
		active_interleave_revoke = (int)device_claim_control_revoke_syscall(
			&active_interleave_fixture->manager,
			active_interleave_fixture->futures[0], 31, 0);
		active_interleave_new_operation = (int)device_claim_pio_read_syscall(
			&active_interleave_fixture->target,
			active_interleave_fixture->futures[2], 0, 1);
	}
	active_pio_depth--;
}

/* Active epoch mapping of old invariant: pio_operation_gate_drain. */
static bool active_device_pio_revoke_gate_test(void) {
	const capability_test_backend_t capability_backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const device_test_backend_t device_backend = {
		.pio_read = discovery_pio_read,
		.pio_write = discovery_pio_write,
		.pio_operation = discovery_pio_operation,
		.irq_route = discovery_irq_route,
		.irq_register_masked = discovery_irq_register,
		.irq_unregister = discovery_irq_unregister,
		.irq_mask = discovery_irq_mask,
		.irq_unmask = discovery_irq_unmask,
	};
	capability_set_test_backend(&capability_backend);
	device_test_backend_set(&device_backend);
	active_claim_fixture_t fixture;
	TEST_CHECK(active_claim_prepare(&fixture, false, 201));
	TEST_CHECK(device_claim_commit_at(&fixture.manager, fixture.proposal, 10) == 0);
	active_interleave_fixture = &fixture;
	active_interleave_revoke = active_interleave_new_operation = INT32_MIN;
	active_interleave_second_operation = INT32_MIN;
	active_pio_depth = 0;
	discovery_pio_interleave = active_pio_revoke_interleave;
	TEST_CHECK(device_claim_pio_read_syscall(&fixture.target, fixture.futures[2],
		0, 1) == 0x5a);
	TEST_CHECK(active_interleave_revoke == -EBUSY
		&& active_interleave_second_operation == 0
		&& active_interleave_new_operation == -EKEYREVOKED
		&& active_pio_depth == 0);
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(active_claim_status(&fixture, &status));
	TEST_CHECK(status.state
		== ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED
		&& status.revoke_reason == 31);
	device_claim_authority_reap(DEVICE_CLAIM_MAX_TRANSACTIONS);
	TEST_CHECK(device_claim_pio_read_syscall(&fixture.target, fixture.futures[2],
		0, 1) == -EKEYREVOKED);
	TEST_CHECK(device_claim_receipt_forget_syscall(&fixture.manager,
		fixture.receipt) == 0);
	active_claim_destroy(&fixture);
	device_test_backend_set(NULL);
	capability_set_test_backend(NULL);
	return true;
}

static void active_mmio_revoke_interleave(void) {
	discovery_mmio_interleave = NULL;
	active_interleave_revoke = (int)device_claim_control_revoke_syscall(
		&active_interleave_fixture->manager,
		active_interleave_fixture->futures[0], 32, 0);
}

static void active_mmio_stop_installs_interleave(void) {
	discovery_mmio_interleave = NULL;
	capability_table_stop_accepting(
		&active_interleave_fixture->target.capabilities);
}

static void active_mmio_preparing_interleave(void) {
	discovery_mmio_interleave = NULL;
	active_mmio_same_request = device_claim_mmio_map_syscall(
		&active_interleave_fixture->target,
		active_interleave_fixture->futures[2],
		(uintptr_t)active_mmio_request);
	zero_experimental_device_mmio_map_request_t conflicting
		= *active_mmio_request;
	conflicting.target_virtual_address += MEM_4K;
	active_mmio_conflicting_request = device_claim_mmio_map_syscall(
		&active_interleave_fixture->target,
		active_interleave_fixture->futures[2], (uintptr_t)&conflicting);
}

/* Active epoch mapping of old invariant: mmio_publication_rollback. */
static bool active_device_mmio_publish_revoke_test(void) {
	const capability_test_backend_t capability_backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const user_copy_test_backend_t user_copy_backend = {
		.copy_from = discovery_copy_from,
		.copy_to = discovery_copy_to,
	};
	const device_test_backend_t device_backend = {
		.map_physical = discovery_map_physical,
		.unmap_physical = discovery_unmap_physical,
	};
	capability_set_test_backend(&capability_backend);
	user_copy_set_test_backend(&user_copy_backend);
	device_test_backend_set(&device_backend);
	active_claim_fixture_t fixture;
	physical_resource_registry_test_reset();
	discovery_mmio_maps = discovery_mmio_unmaps = 0;
	discovery_mmio_map_error = 0;
	TEST_CHECK(active_claim_prepare(&fixture, true, 202));
	TEST_CHECK(device_claim_commit_at(&fixture.manager, fixture.proposal, 10) == 0);
	active_interleave_fixture = &fixture;
	active_interleave_revoke = INT32_MIN;
	discovery_mmio_interleave = active_mmio_revoke_interleave;
	zero_experimental_device_mmio_map_request_t request = {
		.size = ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_REQUEST_SIZE,
		.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		.length = 4096,
		.target_virtual_address = ZERO_USER_VADDR_MIN + 0x300000,
		.request_identity = { .low = 41, .high = 42 },
		.protections = ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_READ
			| ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_WRITE,
		.mapping_flags = ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_FIXED_NOREPLACE,
	};
	int64_t mapping_handle = device_claim_mmio_map_syscall(&fixture.target,
		fixture.futures[2], (uintptr_t)&request);
	TEST_CHECK(mapping_handle > 0);
	TEST_CHECK(active_interleave_revoke == -EBUSY && discovery_mmio_maps == 1
		&& discovery_mmio_unmaps == 1
		&& list_empty(&fixture.target.address_space.mappings));
	kobject_t *mapping = NULL;
	TEST_CHECK(capability_lookup(&fixture.target.capabilities, mapping_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_MMIO_MAPPING,
		ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_UNMAP, &mapping) == -EPIPE
		&& mapping == NULL);
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	device_claim_authority_reap(DEVICE_CLAIM_MAX_TRANSACTIONS);
	TEST_CHECK(device_claim_receipt_forget_syscall(&fixture.manager,
		fixture.receipt) == 0);
	active_claim_destroy(&fixture);
	physical_resource_registry_test_reset();
	device_test_backend_set(NULL);
	user_copy_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	return true;
}

static bool active_device_mmio_publication_failure_test(void) {
	const capability_test_backend_t capability_backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const user_copy_test_backend_t user_copy_backend = {
		.copy_from = discovery_copy_from,
		.copy_to = discovery_copy_to,
	};
	const device_test_backend_t device_backend = {
		.map_physical = discovery_map_physical,
		.unmap_physical = discovery_unmap_physical,
	};
	capability_set_test_backend(&capability_backend);
	user_copy_set_test_backend(&user_copy_backend);
	device_test_backend_set(&device_backend);
	active_claim_fixture_t fixture;
	physical_resource_registry_test_reset();
	discovery_mmio_maps = discovery_mmio_unmaps = 0;
	discovery_mmio_map_error = 0;
	TEST_CHECK(active_claim_prepare(&fixture, true, 203));
	TEST_CHECK(device_claim_commit_at(&fixture.manager, fixture.proposal, 10) == 0);
	zero_experimental_device_mmio_map_request_t request = {
		.size = ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_REQUEST_SIZE,
		.epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		.length = 4096,
		.target_virtual_address = ZERO_USER_VADDR_MIN + 0x310000,
		.request_identity = { .low = 43, .high = 44 },
		.protections = ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_READ
			| ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_WRITE,
		.mapping_flags = ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_FIXED_NOREPLACE,
	};
	discovery_fail_next_capability_allocate = true;
	TEST_CHECK(device_claim_mmio_map_syscall(&fixture.target, fixture.futures[2],
		(uintptr_t)&request) == -ENOMEM);
	TEST_CHECK(discovery_mmio_maps == 0 && discovery_mmio_unmaps == 0
		&& list_empty(&fixture.target.address_space.mappings));
	discovery_mmio_map_error = -ENOMEM;
	TEST_CHECK(device_claim_mmio_map_syscall(&fixture.target, fixture.futures[2],
		(uintptr_t)&request) == -ENOMEM);
	TEST_CHECK(discovery_mmio_maps == 1 && discovery_mmio_unmaps == 0
		&& list_empty(&fixture.target.address_space.mappings));
	active_interleave_fixture = &fixture;
	active_mmio_request = &request;
	active_mmio_same_request = active_mmio_conflicting_request = INT64_MIN;
	discovery_mmio_interleave = active_mmio_preparing_interleave;
	int64_t mapping_handle = device_claim_mmio_map_syscall(&fixture.target,
		fixture.futures[2], (uintptr_t)&request);
	TEST_CHECK(mapping_handle > 0
		&& active_mmio_same_request == -EINPROGRESS
		&& active_mmio_conflicting_request == -EEXIST);
	TEST_CHECK(device_claim_mmio_map_syscall(&fixture.target, fixture.futures[2],
		(uintptr_t)&request) == mapping_handle);
	TEST_CHECK(device_claim_mmio_unmap_syscall(&fixture.target,
		mapping_handle) == 0);
	request.target_virtual_address += 2 * MEM_4K;
	request.request_identity.low++;
	request.request_identity.high++;
	kobject_t *resource_base = NULL;
	TEST_CHECK(capability_lookup(&fixture.target.capabilities, fixture.futures[2],
		KOBJECT_TYPE_DEVICE_CLAIM_MMIO_RESOURCE,
		ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP, &resource_base) == 0);
	device_claim_authority_t *claim = container_of(resource_base,
		device_claim_mmio_resource_object_t, object)->claim;
	discovery_mmio_interleave = active_mmio_stop_installs_interleave;
	TEST_CHECK(device_claim_mmio_map_syscall(&fixture.target, fixture.futures[2],
		(uintptr_t)&request) == -EPIPE);
	TEST_CHECK(discovery_mmio_maps == 3 && discovery_mmio_unmaps == 2
		&& list_empty(&fixture.target.address_space.mappings)
		&& claim->mapping_count == 0 && list_empty(&claim->mappings));
	kobject_put(resource_base);
	TEST_CHECK(device_claim_control_revoke_syscall(&fixture.manager,
		fixture.futures[0], 34, 0) == 0);
	device_claim_authority_reap(DEVICE_CLAIM_MAX_TRANSACTIONS);
	TEST_CHECK(device_claim_receipt_forget_syscall(&fixture.manager,
		fixture.receipt) == 0);
	active_claim_destroy(&fixture);
	discovery_fail_next_capability_allocate = false;
	physical_resource_registry_test_reset();
	device_test_backend_set(NULL);
	user_copy_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	return true;
}

static void active_irq_revoke_interleave(void) {
	discovery_irq_unmask_interleave = NULL;
	active_interleave_revoke = (int)device_claim_control_revoke_syscall(
		&active_interleave_fixture->manager,
		active_interleave_fixture->futures[0], 33, 0);
}

static bool active_irq_backend_prepare(active_claim_fixture_t *fixture,
		uint64_t identity) {
	const capability_test_backend_t capability_backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	const user_copy_test_backend_t user_copy_backend = {
		.copy_from = discovery_copy_from,
		.copy_to = discovery_copy_to,
	};
	const device_test_backend_t device_backend = {
		.pio_read = discovery_pio_read,
		.pio_write = discovery_pio_write,
		.irq_route = discovery_irq_route,
		.irq_register_masked = discovery_irq_register,
		.irq_unregister = discovery_irq_unregister,
		.irq_mask = discovery_irq_mask,
		.irq_unmask = discovery_irq_unmask,
	};
	capability_set_test_backend(&capability_backend);
	user_copy_set_test_backend(&user_copy_backend);
	device_test_backend_set(&device_backend);
	discovery_irq_registers = discovery_irq_unregisters = 0;
	discovery_irq_masks = discovery_irq_unmasks = 0;
	discovery_irq_register_fail_once = discovery_irq_unregister_fail_once = 0;
	discovery_irq_mask_fail_once = discovery_irq_unmask_fail_once = 0;
	discovery_irq_handler = NULL;
	discovery_irq_data = NULL;
	external_vector_test_reset();
	TEST_CHECK(active_claim_prepare(fixture, false, identity));
	return true;
}

static bool active_irq_backend_begin(active_claim_fixture_t *fixture,
		uint64_t identity) {
	TEST_CHECK(active_irq_backend_prepare(fixture, identity));
	TEST_CHECK(device_claim_commit_at(&fixture->manager, fixture->proposal, 10)
		== 0);
	return true;
}

static void active_irq_backend_end(active_claim_fixture_t *fixture) {
	device_claim_authority_reap(DEVICE_CLAIM_MAX_TRANSACTIONS);
	(void)device_claim_receipt_forget_syscall(&fixture->manager, fixture->receipt);
	active_claim_destroy(fixture);
	external_vector_test_reset();
	device_test_backend_set(NULL);
	user_copy_set_test_backend(NULL);
	capability_set_test_backend(NULL);
}

/* Active epoch mapping of old invariants: irq_unmask_revoke and irq_ack_revoke. */
static bool active_device_irq_revoke_races_test(void) {
	active_claim_fixture_t fixture;
	TEST_CHECK(active_irq_backend_begin(&fixture, 203));
	active_interleave_fixture = &fixture;
	active_interleave_revoke = INT32_MIN;
	discovery_irq_unmask_interleave = active_irq_revoke_interleave;
	TEST_CHECK(device_claim_irq_arm_syscall(&fixture.target, fixture.futures[3])
		== -EKEYREVOKED);
	TEST_CHECK(active_interleave_revoke == -EBUSY
		&& discovery_irq_unmasks == 1 && discovery_irq_masks == 1
		&& discovery_irq_unregisters == 1);
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	active_irq_backend_end(&fixture);

	TEST_CHECK(active_irq_backend_begin(&fixture, 204));
	TEST_CHECK(device_claim_irq_arm_syscall(&fixture.target, fixture.futures[3])
		== 0);
	TEST_CHECK(discovery_irq_handler != NULL);
	(void)discovery_irq_handler(NULL, discovery_irq_data);
	zero_experimental_device_irq_delivery_t delivery;
	TEST_CHECK(device_claim_irq_delivery_read_syscall(&fixture.target,
		fixture.futures[3], (uintptr_t)&delivery, sizeof(delivery), 0)
		== sizeof(delivery));
	active_interleave_fixture = &fixture;
	active_interleave_revoke = INT32_MIN;
	discovery_irq_unmask_interleave = active_irq_revoke_interleave;
	TEST_CHECK(device_claim_irq_ack_syscall(&fixture.target, fixture.futures[3],
		delivery.delivery_identity.low, delivery.delivery_identity.high,
		ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM) == -EKEYREVOKED);
	TEST_CHECK(active_interleave_revoke == -EBUSY
		&& discovery_irq_unregisters == 1);
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	active_irq_backend_end(&fixture);
	return true;
}

/* Active epoch mapping of old invariant: irq_cleanup_debt_retry. */
static bool active_device_irq_cleanup_retry_test(void) {
	active_claim_fixture_t fixture;
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(active_irq_backend_prepare(&fixture, 205));
	discovery_irq_register_fail_once = -EIO;
	TEST_CHECK(device_claim_commit_at(&fixture.manager, fixture.proposal, 10)
		== -EIO && discovery_irq_registers == 1
		&& discovery_irq_unregisters == 0);
	uint8_t vector;
	TEST_CHECK(external_vector_allocate(&vector) == 0
		&& vector == discovery_irq_vector);
	TEST_CHECK(external_vector_cancel(vector) == 0);
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED);
	active_irq_backend_end(&fixture);

	TEST_CHECK(active_irq_backend_begin(&fixture, 206));
	discovery_irq_unmask_fail_once = -EIO;
	TEST_CHECK(device_claim_irq_arm_syscall(&fixture.target, fixture.futures[3])
		== -EIO);
	TEST_CHECK(device_claim_irq_arm_syscall(&fixture.target, fixture.futures[3])
		== 0 && discovery_irq_unmasks == 2);
	TEST_CHECK(device_claim_control_revoke_syscall(&fixture.manager,
		fixture.futures[0], 34, 0) == 0);
	active_irq_backend_end(&fixture);

	TEST_CHECK(active_irq_backend_begin(&fixture, 207));
	TEST_CHECK(device_claim_irq_arm_syscall(&fixture.target, fixture.futures[3])
		== 0);
	discovery_irq_mask_fail_once = -EIO;
	TEST_CHECK(device_claim_control_revoke_syscall(&fixture.manager,
		fixture.futures[0], 35, 0) == -EIO);
	TEST_CHECK(discovery_irq_masks == 1 && discovery_irq_unregisters == 0);
	device_claim_authority_reap(1);
	TEST_CHECK(discovery_irq_masks == 2 && discovery_irq_unregisters == 1);
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	active_irq_backend_end(&fixture);

	TEST_CHECK(active_irq_backend_begin(&fixture, 208));
	discovery_irq_unregister_fail_once = -EIO;
	TEST_CHECK(device_claim_control_revoke_syscall(&fixture.manager,
		fixture.futures[0], 36, 0) == -EIO);
	TEST_CHECK(discovery_irq_unregisters == 1);
	device_claim_authority_reap(1);
	TEST_CHECK(discovery_irq_unregisters == 2);
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	active_irq_backend_end(&fixture);

	TEST_CHECK(active_irq_backend_begin(&fixture, 209));
	external_vector_test_fail_release_once(-EIO);
	TEST_CHECK(device_claim_control_revoke_syscall(&fixture.manager,
		fixture.futures[0], 37, 0) == -EIO);
	TEST_CHECK(discovery_irq_unregisters == 1);
	device_claim_authority_reap(1);
	TEST_CHECK(discovery_irq_unregisters == 1);
	TEST_CHECK(external_vector_allocate(&vector) == 0
		&& vector != discovery_irq_vector);
	TEST_CHECK(external_vector_cancel(vector) == 0);
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	active_irq_backend_end(&fixture);
	return true;
}

static bool active_irq_resource_lookup(active_claim_fixture_t *fixture,
		device_claim_irq_resource_object_t **out_resource) {
	kobject_t *base = NULL;
	TEST_CHECK(capability_lookup(&fixture->target.capabilities,
		fixture->futures[3], KOBJECT_TYPE_DEVICE_CLAIM_IRQ_RESOURCE,
		ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_WAIT, &base) == 0);
	*out_resource = container_of(base, device_claim_irq_resource_object_t, object);
	return true;
}

/* Active epoch mapping of old invariants: wait_revoke_winner and delivery_cancel_winner. */
static bool active_device_authority_and_wait_winners_test(void) {
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
	});
	active_claim_fixture_t fixture;
	TEST_CHECK(active_irq_backend_begin(&fixture, 208));
	device_claim_irq_resource_object_t *irq = NULL;
	TEST_CHECK(active_irq_resource_lookup(&fixture, &irq));
	wait_operation_t *operation = NULL;
	uint64_t waiter_usage = 0;
	TEST_CHECK(resource_account_read(fixture.target.resource_account,
		RESOURCE_WAITERS, &waiter_usage, NULL) == 0 && waiter_usage == 0);
	TEST_CHECK(device_claim_irq_test_attach_wait_operation(irq,
		fixture.target.resource_account, &operation) == 0);
	TEST_CHECK(resource_account_read(fixture.target.resource_account,
		RESOURCE_WAITERS, &waiter_usage, NULL) == 0 && waiter_usage == 1);
	TEST_CHECK(device_claim_control_revoke_syscall(&fixture.manager,
		fixture.futures[0], 37, 0) == 0);
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(operation, &detail) == WAIT_RESULT_REVOKED
		&& detail == -EKEYREVOKED && irq->wait_operation == NULL);
	device_claim_irq_wake_waiter(irq, WAIT_RESULT_CONDITION);
	TEST_CHECK(wait_operation_result(operation, NULL) == WAIT_RESULT_REVOKED);
	wait_operation_put(operation);
	wait_operation_reap(8);
	TEST_CHECK(resource_account_read(fixture.target.resource_account,
		RESOURCE_WAITERS, &waiter_usage, NULL) == 0 && waiter_usage == 0);
	kobject_put(&irq->object);
	active_irq_backend_end(&fixture);

	TEST_CHECK(active_irq_backend_begin(&fixture, 209));
	TEST_CHECK(active_irq_resource_lookup(&fixture, &irq));
	TEST_CHECK(device_claim_irq_test_attach_wait_operation(irq,
		fixture.target.resource_account, &operation) == 0);
	device_claim_irq_wake_waiter(irq, WAIT_RESULT_CONDITION);
	device_claim_irq_wake_waiter(irq, WAIT_RESULT_CANCELED);
	TEST_CHECK(wait_operation_result(operation, NULL) == WAIT_RESULT_CONDITION
		&& irq->wait_operation == NULL);
	wait_operation_put(operation);
	wait_operation_reap(8);
	TEST_CHECK(resource_account_read(fixture.target.resource_account,
		RESOURCE_WAITERS, &waiter_usage, NULL) == 0 && waiter_usage == 0);
	kobject_put(&irq->object);
	TEST_CHECK(device_claim_control_revoke_syscall(&fixture.manager,
		fixture.futures[0], 38, 0) == 0);
	active_irq_backend_end(&fixture);

	TEST_CHECK(active_irq_backend_begin(&fixture, 210));
	device_claim_catalog_kill(fixture.catalog);
	zero_experimental_device_receipt_status_record_t status;
	TEST_CHECK(active_claim_status(&fixture, &status)
		&& status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
	active_irq_backend_end(&fixture);
	wait_operation_set_test_backend(NULL);
	return true;
}

static bool device_catalog_bootstrap_test(void) {
	const capability_test_backend_t backend = {
		.allocate = discovery_capability_allocate,
		.free = discovery_capability_free,
		.lock = discovery_capability_lock,
		.unlock = discovery_capability_unlock,
	};
	capability_set_test_backend(&backend);
	process_t authorized = {0};
	process_t wrong = {0};
	capability_table_init(&authorized.capabilities, 8);
	capability_table_init(&wrong.capabilities, 8);
	kobject_init(&authorized.object, KOBJECT_TYPE_PROCESS, discovery_dummy_release);
	kobject_init(&wrong.object, KOBJECT_TYPE_PROCESS, discovery_dummy_release);
	device_discovery_publication_t publication = com2_publication(1);
	TEST_CHECK(device_catalog_bootstrap_publish(&publication) == 0);
	TEST_CHECK(device_catalog_bootstrap_init(&authorized) == 0);
	publication = vga_publication(1);
	TEST_CHECK(device_catalog_bootstrap_publish(&publication) == 0);
	TEST_CHECK(device_catalog_bootstrap_open(&wrong) == -EPERM);
	int64_t handle = device_catalog_bootstrap_open(&authorized);
	TEST_CHECK(handle > 0);
	TEST_CHECK(device_catalog_bootstrap_open(&authorized) == -EPERM);
	TEST_CHECK(device_catalog_bootstrap_publish(&publication) == -EPIPE);
	TEST_CHECK(device_catalog_bootstrap_init(&authorized) == -EALREADY);
	kobject_t *base = NULL;
	TEST_CHECK(capability_lookup(&authorized.capabilities, (cap_handle_t)handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_SCAN, &base) == 0);
	device_discovery_catalog_object_t *opened = container_of(base,
		device_discovery_catalog_object_t, object);
	device_discovery_scan_t scan;
	device_discovery_view_t view;
	TEST_CHECK(device_discovery_scan_open(&opened->domain, true, &scan) == 0);
	TEST_CHECK(device_discovery_scan_next(&scan, &view) == 1);
	device_discovery_view_close(&view);
	TEST_CHECK(device_discovery_scan_next(&scan, &view) == 1);
	device_discovery_view_close(&view);
	TEST_CHECK(device_discovery_scan_next(&scan, &view) == 0);
	device_discovery_scan_close(&scan);
	kobject_put(base);
	TEST_CHECK(capability_close(&authorized.capabilities, (cap_handle_t)handle)
		== 0);
	capability_table_destroy(&authorized.capabilities);
	capability_table_destroy(&wrong.capabilities);
	device_catalog_bootstrap_test_reset();
	kobject_put(&authorized.object);
	kobject_put(&wrong.object);
	capability_set_test_backend(NULL);
	return true;
}

static device_discovery_publication_t vga_publication(uint64_t generation) {
	device_discovery_publication_t publication = {
		.identity = discovery_identity(2),
		.class_identity = {
			.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW,
			.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH,
		},
		.generation = generation,
		.flags = 3,
		.resource_count = 1,
	};
	publication.resources[0] = (device_discovery_resource_t) {
		.key = 21,
		.length = 4096,
		.operation_rights = ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP,
		.minimum_granularity = 4096,
		.resource_epoch = generation,
		.policy0 = 4096,
		.policy1 = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
		.type = DEVICE_DISCOVERY_RESOURCE_MMIO,
		.detail.mmio = {
			.physical_base = UINT64_C(0x100000000),
			.length = 4096,
			.page_granularity = 4096,
			.cache_policy = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
		},
	};
	publication.property_count = 2;
	publication.properties[0] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID,
		.value = 0x1234,
	};
	publication.properties[1] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID,
		.value = 0x1111,
	};
	return publication;
}

static bool discovery_describe_and_stale_test(void) {
	device_discovery_domain_t domain;
	device_discovery_domain_init(&domain);
	device_discovery_publication_t com2 = com2_publication(1);
	device_discovery_publication_t vga = vga_publication(1);
	TEST_CHECK(device_discovery_publish(&domain, &com2) == 0);
	TEST_CHECK(device_discovery_publish(&domain, &vga) == 0);
	device_discovery_scan_t scan;
	TEST_CHECK(device_discovery_scan_open(&domain, false, &scan) == 0);
	device_discovery_view_t com2_view;
	device_discovery_view_t vga_view;
	TEST_CHECK(device_discovery_scan_next(&scan, &com2_view) == 1);
	TEST_CHECK(device_discovery_scan_next(&scan, &vga_view) == 1);
	TEST_CHECK(device_discovery_scan_next(&scan, &vga_view) == 0);
	TEST_CHECK(device_discovery_scan_next(&scan, &vga_view) == 0);

	uint8_t summary[72];
	memset(summary, 0xa5, sizeof(summary));
	TEST_CHECK(device_discovery_view_describe(&com2_view, 0, NULL, 0, 0)
		== 72);
	TEST_CHECK(device_discovery_view_describe(&com2_view, 0, summary, 71, 0)
		== -EMSGSIZE && summary[0] == 0xa5);
	TEST_CHECK(device_discovery_view_describe(&com2_view, 0, summary,
		sizeof(summary), 0) == 72);
	zero_experimental_device_record_header_t header;
	memcpy(&header, summary, sizeof(header));
	TEST_CHECK(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY
		&& header.size == 72);
	TEST_CHECK(device_discovery_view_describe(&com2_view, 8, summary,
		sizeof(summary), 0) == -EINVAL);
	TEST_CHECK(device_discovery_view_describe(&com2_view, 0, summary,
		sizeof(summary), 1) == -EINVAL);
	uint8_t saved[DEVICE_DISCOVERY_MAX_RECORD_BYTES];
	memcpy(saved, com2_view.records, com2_view.record_bytes);
	uint32_t saved_size = com2_view.record_bytes;

	com2.generation = 2;
	TEST_CHECK(device_discovery_publish(&domain, &com2) == 0);
	TEST_CHECK(device_discovery_view_revalidate(&com2_view) == -ESTALE);
	TEST_CHECK(com2_view.record_bytes == saved_size
		&& memcmp(com2_view.records, saved, saved_size) == 0);
	TEST_CHECK(device_discovery_remove(&domain, &vga.identity) == 0);
	TEST_CHECK(device_discovery_view_revalidate(&vga_view) == -ENODEV);
	TEST_CHECK(device_discovery_publish(&domain, &vga) == -ESTALE);
	vga.generation = 2;
	TEST_CHECK(device_discovery_publish(&domain, &vga) == 0);
	TEST_CHECK(device_discovery_view_revalidate(&vga_view) == -ESTALE);

	device_discovery_domain_kill(&domain);
	TEST_CHECK(device_discovery_view_revalidate(&com2_view) == -EPERM);
	TEST_CHECK(device_discovery_scan_next(&scan, &vga_view) == -EPERM);
	TEST_CHECK(device_discovery_view_describe(&com2_view, 0, summary,
		sizeof(summary), 0) == 72);
	device_discovery_scan_close(&scan);
	device_discovery_view_close(&com2_view);
	device_discovery_view_close(&vga_view);
	TEST_CHECK(domain.live_scans == 0 && domain.live_views == 0
		&& device_discovery_domain_release(&domain));
	return true;
}

static bool discovery_quota_and_retry_test(void) {
	device_discovery_domain_t domain;
	device_discovery_domain_init(&domain);
	device_discovery_publication_t com2 = com2_publication(1);
	TEST_CHECK(device_discovery_publish(&domain, &com2) == 0);
	device_discovery_scan_t scans[DEVICE_DISCOVERY_MAX_SCANS + 1];
	for(uint32_t i = 0; i < DEVICE_DISCOVERY_MAX_SCANS; i++)
		TEST_CHECK(device_discovery_scan_open(&domain, false, &scans[i]) == 0);
	TEST_CHECK(device_discovery_scan_open(&domain,
		false, &scans[DEVICE_DISCOVERY_MAX_SCANS]) == -EDQUOT);
	device_discovery_scan_close(&scans[0]);
	TEST_CHECK(device_discovery_scan_open(&domain,
		false, &scans[DEVICE_DISCOVERY_MAX_SCANS]) == 0);
	for(uint32_t i = 1; i <= DEVICE_DISCOVERY_MAX_SCANS; i++)
		device_discovery_scan_close(&scans[i]);

	device_discovery_scan_t scan;
	TEST_CHECK(device_discovery_scan_open(&domain, false, &scan) == 0);
	device_discovery_view_t views[DEVICE_DISCOVERY_MAX_VIEWS];
	for(uint32_t i = 0; i < DEVICE_DISCOVERY_MAX_VIEWS; i++) {
		device_discovery_scan_t one;
		TEST_CHECK(device_discovery_scan_open(&domain, false, &one) == 0);
		TEST_CHECK(device_discovery_scan_next(&one, &views[i]) == 1);
		device_discovery_scan_close(&one);
	}
	device_discovery_view_t blocked;
	TEST_CHECK(device_discovery_scan_next(&scan, &blocked) == -EDQUOT);
	device_discovery_view_close(&views[0]);
	TEST_CHECK(device_discovery_scan_next(&scan, &blocked) == 1);
	device_discovery_view_close(&blocked);
	for(uint32_t i = 1; i < DEVICE_DISCOVERY_MAX_VIEWS; i++)
		device_discovery_view_close(&views[i]);
	device_discovery_scan_close(&scan);
	device_discovery_domain_kill(&domain);
	TEST_CHECK(domain.live_scans == 0 && domain.live_views == 0
		&& device_discovery_domain_release(&domain));
	return true;
}

bool device_discovery_test(void) {
	return discovery_describe_and_stale_test()
		&& discovery_quota_and_retry_test()
		&& discovery_privileged_details_test()
		&& discovery_publication_validation_test()
		&& discovery_close_gate_test()
		&& discovery_capability_adapter_test()
		&& device_claim_profile_test()
		&& device_claim_manifest_test()
		&& device_claim_transaction_test()
		&& device_claim_publication_test()
		&& device_claim_vga_commit_test()
		&& device_claim_com2_commit_test()
		&& device_claim_commit_revalidate_test()
		&& device_claim_singleton_exclusion_test()
		&& device_claim_ahci_prepare_rollback_test()
		&& active_device_pio_revoke_gate_test()
		&& active_device_mmio_publish_revoke_test()
		&& active_device_mmio_publication_failure_test()
		&& active_device_irq_revoke_races_test()
		&& active_device_irq_cleanup_retry_test()
		&& active_device_authority_and_wait_winners_test()
		&& device_catalog_bootstrap_test();
}
