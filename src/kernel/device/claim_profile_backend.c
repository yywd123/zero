#include <kernel/device_claim_profile_backend.h>

#include <kernel/device_claim_authority.h>
#include <kernel/device_claim_manifest.h>
#include <kernel/io.h>
#include <kernel/pio_lease.h>
#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#endif

#include <utils/memutils.h>

#define COM2_PIO_BASE UINT16_C(0x2f8)
#define COM2_PIO_LENGTH UINT64_C(8)
#define COM2_ISA_IRQ UINT8_C(3)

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

static bool pci_mmio_publication_valid(
		const device_discovery_publication_t *publication) {
	if(publication->locator.kind
			!= DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION
			|| publication->resource_count == 0
			|| publication->resource_count > DEVICE_CLAIM_PROFILE_MAX_RESOURCES)
		return false;
	/*
	 * 一个 PCI function 可以有多个 MMIO aperture（例如 VGA 的 LFB 与
	 * register BAR）。这里只要求全部是 MMIO；每个 aperture 在 prepare
	 * 时各自建立 physical lease，map 时按资源自己的 lease_slot 验证。
	 */
	for(uint16_t i = 0; i < publication->resource_count; i++) {
		const device_discovery_resource_t *resource
			= &publication->resources[i];
		if(resource->type != DEVICE_DISCOVERY_RESOURCE_MMIO
				|| resource->operation_rights
					!= ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP
				|| resource->length == 0
				|| resource->detail.mmio.length != resource->length
				|| resource->detail.mmio.page_granularity
					!= resource->minimum_granularity)
			return false;
	}
	return true;
}

int device_claim_profile_select(
		const device_discovery_publication_t *publication,
		device_claim_backend_kind_t *out_kind) {
	if(!publication || !out_kind) return -EINVAL;
	*out_kind = DEVICE_CLAIM_BACKEND_NONE;
	if(pci_mmio_publication_valid(publication)) {
		*out_kind = DEVICE_CLAIM_BACKEND_PCI_MMIO;
		return 0;
	}
	if(!com2_publication_valid(publication)) return -ENOTSUP;
	*out_kind = DEVICE_CLAIM_BACKEND_COM2_UART;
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
	/* 端口范围独占：第二个 claim 拿同一段必须在这里失败。 */
	int ret = pio_lease_acquire((uint16_t)resources->pio->detail.base,
		(uint16_t)resources->pio->detail.length, claim);
	if(ret != 0) return ret;
	ret = device_claim_authority_prepare_isa_irq(claim, resources->irq,
		COM2_ISA_IRQ);
	if(ret != 0) pio_lease_release_owner(claim);
	return ret;
}

static int prepare_pci_mmio(device_claim_authority_t *claim,
		const device_claim_staged_resources_t *resources) {
	if(!claim || !resources || resources->mmio_count == 0) return -EPERM;
	/*
	 * 每个 MMIO aperture 单独建立 physical lease；map 时按资源自己的
	 * lease_slot 验证，不再只允许“第一个 aperture”。
	 */
	for(uint16_t i = 0; i < resources->mmio_count; i++) {
		int ret = device_claim_authority_prepare_mmio(claim,
			resources->mmios[i]);
		if(ret != 0) return ret;
	}
	return 0;
}

static int quiesce_pci_mmio(device_claim_authority_t *claim) {
	(void)claim;
	return 0;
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

static const device_claim_profile_backend_t backends[] = {
	[DEVICE_CLAIM_BACKEND_COM2_UART] = {
		.kind = DEVICE_CLAIM_BACKEND_COM2_UART,
		.prepare = prepare_com2,
		.quiesce = quiesce_com2,
	},
	[DEVICE_CLAIM_BACKEND_PCI_MMIO] = {
		.kind = DEVICE_CLAIM_BACKEND_PCI_MMIO,
		.prepare = prepare_pci_mmio,
		.quiesce = quiesce_pci_mmio,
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
		.locator = {
			.kind = DEVICE_DISCOVERY_LOCATOR_LEGACY_IO,
			.legacy_base = COM2_PIO_BASE,
			.legacy_length = COM2_PIO_LENGTH,
		},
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
