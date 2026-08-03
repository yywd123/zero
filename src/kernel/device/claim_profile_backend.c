#include <kernel/device_claim_profile_backend.h>

#ifdef ZERO_HOST_TEST
#include <acpi/dmar.h>
#endif
#include <kernel/device_claim_authority.h>

#include <kernel/io.h>
#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#endif

#include <utils/memutils.h>

#define COM2_PIO_BASE UINT16_C(0x2f8)
#define COM2_PIO_LENGTH UINT64_C(8)
#define COM2_ISA_IRQ UINT8_C(3)
#define BOCHS_VGA_VENDOR_ID UINT32_C(0x1234)
#define BOCHS_VGA_DEVICE_ID UINT32_C(0x1111)
#define AHCI_VENDOR_ID UINT32_C(0x8086)
#define AHCI_DEVICE_ID UINT32_C(0x2922)

static bool identity_equal(zero_experimental_device_identity_t a,
		zero_experimental_device_identity_t b) {
	return a.low == b.low && a.high == b.high;
}

static bool property_is(const device_discovery_publication_t *publication,
		uint32_t namespace_id, uint32_t key, uint32_t value) {
	for(uint16_t i = 0; i < publication->property_count; i++)
		if(publication->properties[i].namespace_id == namespace_id
				&& publication->properties[i].key == key
				&& publication->properties[i].value == value)
			return true;
	return false;
}

static bool com2_publication_valid(
		const device_discovery_publication_t *publication) {
	if(!identity_equal(publication->class_identity,
			(zero_experimental_device_identity_t) {
				.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW,
				.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH,
			})
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE,
				ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2)
			|| publication->resource_count != 2)
		return false;
	bool pio = false;
	bool irq = false;
	for(uint16_t i = 0; i < publication->resource_count; i++) {
		const device_discovery_resource_t *resource = &publication->resources[i];
		if(resource->type == DEVICE_DISCOVERY_RESOURCE_PIO
				&& resource->operation_rights
					== ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK
				&& resource->length == COM2_PIO_LENGTH
				&& resource->minimum_granularity == 1
				&& resource->policy0 == ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK
				&& resource->policy1 == 0
				&& resource->detail.pio.base == COM2_PIO_BASE
				&& resource->detail.pio.length == COM2_PIO_LENGTH)
			pio = true;
		else if(resource->type == DEVICE_DISCOVERY_RESOURCE_IRQ
				&& resource->operation_rights
					== ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK
				&& resource->length == 1
				&& resource->minimum_granularity == 1
				&& resource->policy0
					== ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE
				&& resource->policy1 == 0
				&& resource->detail.irq.route_kind
					== ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI
				&& resource->detail.irq.source == COM2_ISA_IRQ
				&& resource->detail.irq.trigger
					== ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL
				&& resource->detail.irq.polarity
					== ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH)
			irq = true;
		else return false;
	}
	return pio && irq;
}

static bool bochs_vga_publication_valid(
		const device_discovery_publication_t *publication) {
	if(!identity_equal(publication->class_identity,
			(zero_experimental_device_identity_t) {
				.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW,
				.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH,
			})
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID,
				BOCHS_VGA_VENDOR_ID)
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID,
				BOCHS_VGA_DEVICE_ID)
			|| publication->resource_count != 1)
		return false;
	const device_discovery_resource_t *resource = &publication->resources[0];
	return resource->type == DEVICE_DISCOVERY_RESOURCE_MMIO
		&& resource->operation_rights == ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP
		&& resource->length == MEM_4K
		&& resource->minimum_granularity == MEM_4K
		&& resource->policy0 == MEM_4K
		&& resource->policy1 == ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC
		&& (resource->detail.mmio.physical_base & MEM_4KMASK) == 0
		&& resource->detail.mmio.length == MEM_4K;
}

static bool ahci_publication_valid(
		const device_discovery_publication_t *publication) {
	const device_discovery_private_binding_t *binding
		= &publication->private_binding;
	if(binding->flags != (DEVICE_DISCOVERY_PRIVATE_PCI_BINDING
			| DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON)
			|| binding->segment != 0 || binding->bus != 0
			|| binding->device != 4 || binding->function != 0
			|| binding->requester_id != 0x20
			|| binding->group_member_count != 1
			|| binding->group_generation == 0
			|| publication->property_count != 5
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID, AHCI_VENDOR_ID)
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID, AHCI_DEVICE_ID)
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_CLASS, 1)
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_SUBCLASS, 6)
			|| !property_is(publication,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
				ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_PROG_IF, 1)
			|| publication->resource_count != 1)
		return false;
	const device_discovery_resource_t *resource = &publication->resources[0];
	return resource->type == DEVICE_DISCOVERY_RESOURCE_MMIO
		&& resource->operation_rights == ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP
		&& resource->length == MEM_4K
		&& resource->minimum_granularity == MEM_4K
		&& resource->policy0 == MEM_4K
		&& resource->policy1 == ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC
		&& (resource->detail.mmio.physical_base & MEM_4KMASK) == 0
		&& resource->detail.mmio.length == MEM_4K
		&& resource->detail.mmio.page_granularity == MEM_4K
		&& resource->detail.mmio.cache_policy
			== ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC;
}

int device_claim_profile_select(
		const device_discovery_publication_t *publication,
		device_claim_backend_kind_t *out_kind) {
	if(!publication || !out_kind) return -EINVAL;
	*out_kind = DEVICE_CLAIM_BACKEND_NONE;
	if(com2_publication_valid(publication))
		*out_kind = DEVICE_CLAIM_BACKEND_COM2_UART;
	else if(bochs_vga_publication_valid(publication))
		*out_kind = DEVICE_CLAIM_BACKEND_QEMU_BOCHS_VGA;
	else if(ahci_publication_valid(publication))
		*out_kind = DEVICE_CLAIM_BACKEND_Q35_ICH9_AHCI_D2;
	else return -ENOTSUP;
	return 0;
}

static int prepare_com2(device_claim_authority_t *claim,
		const device_claim_staged_resources_t *resources) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *test_backend = device_test_backend_get();
	if(test_backend->claim_prepare)
		test_backend->claim_prepare(DEVICE_CLAIM_BACKEND_COM2_UART);
#endif
	if(!resources->pio || !resources->irq
			|| resources->pio->detail.base != COM2_PIO_BASE
			|| resources->pio->detail.length != COM2_PIO_LENGTH
			|| resources->irq->detail.route_kind
				!= ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI
			|| resources->irq->detail.source != COM2_ISA_IRQ
			|| resources->irq->detail.trigger
				!= ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL
			|| resources->irq->detail.polarity
				!= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH)
		return -EPERM;
	return device_claim_authority_prepare_isa_irq(claim, resources->irq,
		COM2_ISA_IRQ);
}

static int quiesce_com2(device_claim_authority_t *claim) {
	(void)claim;
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(!backend->pio_write || !backend->pio_read) return -ENOTSUP;
	int ret = backend->pio_write(COM2_PIO_BASE + 3, 1, 0x03);
	if(ret == 0) ret = backend->pio_write(COM2_PIO_BASE + 1, 1, 0);
	if(ret == 0) ret = backend->pio_write(COM2_PIO_BASE + 4, 1, 0);
	if(ret == 0) ret = backend->pio_write(COM2_PIO_BASE + 2, 1, 0x07);
	uint32_t ignored;
	if(ret == 0) ret = backend->pio_read(COM2_PIO_BASE + 2, 1, &ignored);
	if(ret == 0) ret = backend->pio_read(COM2_PIO_BASE + 5, 1, &ignored);
	if(ret == 0) ret = backend->pio_read(COM2_PIO_BASE, 1, &ignored);
	return ret;
#else
	io_write8(COM2_PIO_BASE + 3, 0x03);
	io_write8(COM2_PIO_BASE + 1, 0);
	io_write8(COM2_PIO_BASE + 4, 0);
	io_write8(COM2_PIO_BASE + 2, 0x07);
	(void)io_read8(COM2_PIO_BASE + 2);
	(void)io_read8(COM2_PIO_BASE + 5);
	(void)io_read8(COM2_PIO_BASE);
	return 0;
#endif
}

static int prepare_bochs_vga(device_claim_authority_t *claim,
		const device_claim_staged_resources_t *resources) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *test_backend = device_test_backend_get();
	if(test_backend->claim_prepare)
		test_backend->claim_prepare(DEVICE_CLAIM_BACKEND_QEMU_BOCHS_VGA);
#endif
	if(!resources->mmio) return -EPERM;
	return device_claim_authority_prepare_mmio(claim, resources->mmio);
}

static int prepare_ahci_unsupported(device_claim_authority_t *claim,
		const device_claim_staged_resources_t *resources) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *test_backend = device_test_backend_get();
	if(test_backend->claim_prepare)
		test_backend->claim_prepare(DEVICE_CLAIM_BACKEND_Q35_ICH9_AHCI_D2);
#endif
	(void)claim;
	(void)resources;
	return -ENOTSUP;
}

static int quiesce_noop(device_claim_authority_t *claim) {
	(void)claim;
	return 0;
}

static const device_claim_profile_backend_t backends[] = {
	[DEVICE_CLAIM_BACKEND_COM2_UART] = {
		.kind = DEVICE_CLAIM_BACKEND_COM2_UART,
		.prepare = prepare_com2,
		.quiesce = quiesce_com2,
	},
	[DEVICE_CLAIM_BACKEND_QEMU_BOCHS_VGA] = {
		.kind = DEVICE_CLAIM_BACKEND_QEMU_BOCHS_VGA,
		.prepare = prepare_bochs_vga,
		.quiesce = quiesce_noop,
	},
	[DEVICE_CLAIM_BACKEND_Q35_ICH9_AHCI_D2] = {
		.kind = DEVICE_CLAIM_BACKEND_Q35_ICH9_AHCI_D2,
		.prepare = prepare_ahci_unsupported,
		.quiesce = quiesce_noop,
	},
};

const device_claim_profile_backend_t *device_claim_profile_backend_get(
		device_claim_backend_kind_t kind) {
	if(kind <= DEVICE_CLAIM_BACKEND_NONE
			|| kind >= sizeof(backends) / sizeof(backends[0])
			|| backends[kind].kind != kind)
		return NULL;
	return &backends[kind];
}

static zero_experimental_device_identity_t identity(uint64_t value) {
	return (zero_experimental_device_identity_t) {
		.low = value,
		.high = value ^ UINT64_C(0xa5a55a5af0f00f0f),
	};
}

void device_claim_profile_com2_publication(
		device_discovery_publication_t *publication) {
	*publication = (device_discovery_publication_t) {
		.identity = identity(1),
		.class_identity = {
			.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW,
			.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH,
		},
		.generation = 1,
		.flags = ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
			| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE,
		.resource_count = 2,
		.property_count = 1,
	};
	publication->properties[0] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE,
		.value = ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2,
	};
	publication->resources[0] = (device_discovery_resource_t) {
		.key = 11,
		.length = COM2_PIO_LENGTH,
		.operation_rights = ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK,
		.minimum_granularity = 1,
		.resource_epoch = 1,
		.policy0 = ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK,
		.type = DEVICE_DISCOVERY_RESOURCE_PIO,
		.detail.pio = { .base = COM2_PIO_BASE, .length = COM2_PIO_LENGTH,
			.width_mask = ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK },
	};
	publication->resources[1] = (device_discovery_resource_t) {
		.key = 12,
		.length = 1,
		.operation_rights = ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK,
		.minimum_granularity = 1,
		.resource_epoch = 1,
		.policy0 = ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE,
		.type = DEVICE_DISCOVERY_RESOURCE_IRQ,
		.detail.irq = {
			.route_kind = ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI,
			.source = COM2_ISA_IRQ,
			.trigger = ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL,
			.polarity = ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH,
		},
	};
}

void device_claim_profile_bochs_vga_publication(uintptr_t physical_base,
		uint64_t length, device_discovery_publication_t *publication) {
	*publication = (device_discovery_publication_t) {
		.identity = identity(2),
		.class_identity = {
			.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW,
			.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH,
		},
		.generation = 1,
		.flags = ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
			| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE,
		.resource_count = 1,
		.property_count = 2,
	};
	publication->properties[0] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID,
		.value = BOCHS_VGA_VENDOR_ID,
	};
	publication->properties[1] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID,
		.value = BOCHS_VGA_DEVICE_ID,
	};
	publication->resources[0] = (device_discovery_resource_t) {
		.key = 21,
		.length = length,
		.operation_rights = ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP,
		.minimum_granularity = MEM_4K,
		.resource_epoch = 1,
		.policy0 = MEM_4K,
		.policy1 = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
		.type = DEVICE_DISCOVERY_RESOURCE_MMIO,
		.detail.mmio = {
			.physical_base = physical_base,
			.length = length,
			.page_granularity = MEM_4K,
			.cache_policy = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
		},
	};
}

#ifdef ZERO_HOST_TEST
void device_claim_profile_ahci_test_publication(uintptr_t physical_base,
		device_discovery_publication_t *publication) {
	pci_device_t target = {
		.segment = 0,
		.bus = 0,
		.dev = 4,
		.func = 0,
		.vendor_id = AHCI_VENDOR_ID,
		.device_id = AHCI_DEVICE_ID,
		.class_code = 1,
		.subclass = 6,
		.prog_if = 1,
		.header_type = PCI_HEADER_TYPE_NORMAL,
	};
	pci_topology_view_t pci = {.devices = {&target}, .count = 1};
	dmar_topology_t dmar = {
		.proof_generation = 1,
		.host_address_width = 47,
		.drhd_count = 1,
		.entry_count = 1,
		.proof_supported = true,
		.drhds = {{
			.segment = 0,
			.register_base = 0xfed90000,
			.include_all = true,
		}},
	};
	device_discovery_private_binding_t binding = {0};
	int proof_ret = dmar_ahci_d2_binding(&dmar, &pci, &target, &binding);
	if(proof_ret != 0) return;
	*publication = (device_discovery_publication_t) {
		.identity = identity(3),
		.class_identity = identity(0x10601),
		.generation = 1,
		.flags = ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
			| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE,
		.resource_count = 1,
		.property_count = 5,
		.private_binding = binding,
	};
	publication->properties[0] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID,
		.value = AHCI_VENDOR_ID,
	};
	publication->properties[1] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID,
		.value = AHCI_DEVICE_ID,
	};
	publication->properties[2] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_CLASS,
		.value = 1,
	};
	publication->properties[3] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_SUBCLASS,
		.value = 6,
	};
	publication->properties[4] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_PROG_IF,
		.value = 1,
	};
	publication->resources[0] = (device_discovery_resource_t) {
		.key = 31,
		.length = MEM_4K,
		.operation_rights = ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP,
		.minimum_granularity = MEM_4K,
		.resource_epoch = 1,
		.policy0 = MEM_4K,
		.policy1 = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
		.type = DEVICE_DISCOVERY_RESOURCE_MMIO,
		.detail.mmio = {
			.physical_base = physical_base,
			.length = MEM_4K,
			.page_granularity = MEM_4K,
			.cache_policy = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
		},
	};
}
#endif
