#include <kernel/device_irq_route_msix_pci.h>

#include <zero/errno.h>

#define MSIX_CAP_MIN_OFFSET 0x40u
#define MSIX_CAP_MAX_OFFSET (DEVICE_IRQ_ROUTE_MSIX_PCI_CONFIG_SIZE - 12u)
#define MSIX_CAP_HEADER_SIZE 4u
#define MSIX_CAP_CONTROL 0x0002u
#define MSIX_CAP_TABLE 0x0004u
#define MSIX_CAP_PBA 0x0008u
#define MSIX_CONTROL_TABLE_SIZE_MASK 0x07ffu
#define MSIX_CONTROL_FUNCTION_MASK (1u << 14)
#define MSIX_CONTROL_ENABLE (1u << 15)
#define MSIX_TABLE_ENTRY_SIZE 16u
#define MSIX_VECTOR_CONTROL_MASK 0x00000001u
#define PCI_STATUS_CAPABILITIES 0x0010u
#define PCI_CONFIG_STATUS 0x06u
#define PCI_CONFIG_CAP_PTR 0x34u

static int address_check(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address) {
	if(!ops || !address) return -EINVAL;
	if(address->device >= 32u || address->function >= 8u)
		return -EINVAL;
	if(!ops->read_config || !ops->write_config) return -ENOTSUP;
	return 0;
}

static int config_read(const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t *out) {
	if(!out) return -EINVAL;
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	if((uint32_t)offset + width > DEVICE_IRQ_ROUTE_MSIX_PCI_CONFIG_SIZE)
		return -ERANGE;
	uint32_t value = 0;
	int ret = ops->read_config(ops->context, address, offset, width, &value);
	if(ret != 0) return ret;
	if(width == 1u) value &= 0xffu;
	else if(width == 2u) value &= 0xffffu;
	else value &= 0xffffffffu;
	*out = value;
	return 0;
}

static int config_write(const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t value) {
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	if((uint32_t)offset + width > DEVICE_IRQ_ROUTE_MSIX_PCI_CONFIG_SIZE)
		return -ERANGE;
	return ops->write_config(ops->context, address, offset, width, value);
}

int device_irq_route_msix_pci_discover(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		uint8_t allowed_bir, uint32_t bar_length,
		device_irq_route_msix_pci_cap_t *out) {
	int ret = address_check(ops, address);
	if(ret != 0) return ret;
	if(!out || allowed_bir > 7u || bar_length == 0) return -EINVAL;

	uint32_t status = 0;
	ret = config_read(ops, address, PCI_CONFIG_STATUS, 2, &status);
	if(ret != 0) return ret;
	if((status & PCI_STATUS_CAPABILITIES) == 0)
		return -ENOTSUP;

	uint32_t pointer = 0;
	ret = config_read(ops, address, PCI_CONFIG_CAP_PTR, 1, &pointer);
	if(ret != 0) return ret;
	if(pointer == 0) return -ENODEV;

	uint64_t visited[4] = {0, 0, 0, 0};
	for(unsigned int step = 0; step < DEVICE_IRQ_ROUTE_MSIX_PCI_MAX_CAPS;
			step++) {
		if(pointer < MSIX_CAP_MIN_OFFSET
				|| pointer + MSIX_CAP_HEADER_SIZE
					> DEVICE_IRQ_ROUTE_MSIX_PCI_CONFIG_SIZE
				|| (pointer & 3u) != 0)
			return -EIO;
		uint64_t bit = UINT64_C(1) << (pointer & 63u);
		uint64_t *word = &visited[pointer >> 6];
		if((*word & bit) != 0) return -ELOOP;
		*word |= bit;

		uint32_t header = 0;
		ret = config_read(ops, address, (uint16_t)pointer, 2, &header);
		if(ret != 0) return ret;
		uint8_t cap_id = (uint8_t)(header & 0xffu);
		uint8_t next = (uint8_t)((header >> 8) & 0xffu);
		if(cap_id == DEVICE_IRQ_ROUTE_MSIX_PCI_CAP_ID) {
			if(pointer > MSIX_CAP_MAX_OFFSET) return -EIO;
			uint32_t control = 0;
			ret = config_read(ops, address,
				(uint16_t)pointer + MSIX_CAP_CONTROL, 2, &control);
			if(ret != 0) return ret;
			uint32_t table = 0;
			ret = config_read(ops, address,
				(uint16_t)pointer + MSIX_CAP_TABLE, 4, &table);
			if(ret != 0) return ret;
			uint32_t pba = 0;
			ret = config_read(ops, address,
				(uint16_t)pointer + MSIX_CAP_PBA, 4, &pba);
			if(ret != 0) return ret;

			uint16_t table_size =
				(uint16_t)((control & MSIX_CONTROL_TABLE_SIZE_MASK) + 1u);
			uint8_t table_bir = (uint8_t)(table & 0x7u);
			uint32_t table_offset = table & ~0x7u;
			if(table_bir != allowed_bir) return -ENOTSUP;
			uint64_t table_end = (uint64_t)table_offset
				+ (uint64_t)table_size * MSIX_TABLE_ENTRY_SIZE;
			if(table_end > bar_length) return -ERANGE;

			*out = (device_irq_route_msix_pci_cap_t) {
				.capability_offset = (uint16_t)pointer,
				.message_control = (uint16_t)control,
				.table_size = table_size,
				.table_bir = table_bir,
				.table_offset = table_offset,
				.pba_bir = (uint8_t)(pba & 0x7u),
				.pba_offset = pba & ~0x7u,
				.bar_length = bar_length,
			};
			return 0;
		}
		if(next == 0) return -ENODEV;
		pointer = next;
	}
	return -ELOOP;
}

int device_irq_route_msix_pci_set_enabled(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		const device_irq_route_msix_pci_cap_t *cap, bool enabled,
		bool *out_verified) {
	if(out_verified) *out_verified = false;
	int ret = address_check(ops, address);
	if(ret != 0) return ret;
	if(!cap || cap->capability_offset < MSIX_CAP_MIN_OFFSET
			|| cap->capability_offset > MSIX_CAP_MAX_OFFSET)
		return -EINVAL;

	uint16_t offset = (uint16_t)(cap->capability_offset + MSIX_CAP_CONTROL);
	uint32_t control = 0;
	ret = config_read(ops, address, offset, 2, &control);
	if(ret != 0) return ret;
	uint32_t wanted = control & ~MSIX_CONTROL_ENABLE;
	if(enabled) wanted |= MSIX_CONTROL_ENABLE;
	ret = config_write(ops, address, offset, 2, wanted);
	if(ret != 0) return ret;
	uint32_t readback = 0;
	ret = config_read(ops, address, offset, 2, &readback);
	if(ret != 0) return ret;
	bool verified = (readback & MSIX_CONTROL_ENABLE)
		== (wanted & MSIX_CONTROL_ENABLE);
	if(out_verified) *out_verified = verified;
	return verified ? 0 : -EIO;
}

static int entry_validate(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		const device_irq_route_msix_pci_cap_t *cap,
		uint16_t table_entry, uint32_t *out_offset) {
	int ret = address_check(ops, address);
	if(ret != 0) return ret;
	if(!cap || !out_offset) return -EINVAL;
	if(!ops->read_table || !ops->write_table) return -ENOTSUP;
	if(table_entry >= cap->table_size) return -EINVAL;
	uint64_t offset = (uint64_t)cap->table_offset
		+ (uint64_t)table_entry * MSIX_TABLE_ENTRY_SIZE;
	if(offset + MSIX_TABLE_ENTRY_SIZE > cap->bar_length)
		return -ERANGE;
	*out_offset = (uint32_t)offset;
	return 0;
}

int device_irq_route_msix_pci_read_entry(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		const device_irq_route_msix_pci_cap_t *cap,
		uint16_t table_entry, uint64_t *out_address, uint32_t *out_data,
		bool *out_masked) {
	if(!out_address || !out_data || !out_masked) return -EINVAL;
	uint32_t offset = 0;
	int ret = entry_validate(ops, address, cap, table_entry, &offset);
	if(ret != 0) return ret;
	uint32_t low = 0, high = 0, data = 0, vector_control = 0;
	ret = ops->read_table(ops->context, address, offset, &low);
	if(ret != 0) return ret;
	ret = ops->read_table(ops->context, address, offset + 4u, &high);
	if(ret != 0) return ret;
	ret = ops->read_table(ops->context, address, offset + 8u, &data);
	if(ret != 0) return ret;
	ret = ops->read_table(ops->context, address, offset + 12u,
		&vector_control);
	if(ret != 0) return ret;
	if((vector_control & ~MSIX_VECTOR_CONTROL_MASK) != 0)
		return -EIO;
	*out_address = (uint64_t)low | ((uint64_t)high << 32);
	*out_data = data;
	*out_masked = (vector_control & MSIX_VECTOR_CONTROL_MASK) != 0;
	return 0;
}

int device_irq_route_msix_pci_write_entry(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		const device_irq_route_msix_pci_cap_t *cap,
		uint16_t table_entry, uint64_t message_address, uint32_t data,
		bool masked) {
	uint32_t offset = 0;
	int ret = entry_validate(ops, address, cap, table_entry, &offset);
	if(ret != 0) return ret;
	uint32_t vector_control = masked ? MSIX_VECTOR_CONTROL_MASK : 0;
	/* masked 写入先遮住 entry，避免期间 unmasked 地改变地址/data。 */
	if(masked) {
		ret = ops->write_table(ops->context, address, offset + 12u,
			vector_control);
		if(ret != 0) return ret;
	}
	ret = ops->write_table(ops->context, address, offset,
		(uint32_t)message_address);
	if(ret != 0) return ret;
	ret = ops->write_table(ops->context, address, offset + 4u,
		(uint32_t)(message_address >> 32));
	if(ret != 0) return ret;
	ret = ops->write_table(ops->context, address, offset + 8u, data);
	if(ret != 0) return ret;
	return ops->write_table(ops->context, address, offset + 12u,
		vector_control);
}
