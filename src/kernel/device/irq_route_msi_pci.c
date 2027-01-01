#include <kernel/device_irq_route_msi_pci.h>

#include <zero/errno.h>

#define MSI_CAP_MIN_OFFSET 0x40u
#define MSI_CAP_HEADER_SIZE 4u
#define MSI_CAP_CONTROL 0x02u
#define MSI_CONFIG_STATUS 0x06u
#define MSI_CONFIG_CAP_PTR 0x34u
#define PCI_STATUS_CAPABILITIES 0x0010u
#define MSI_CONTROL_ENABLE 0x0001u
#define MSI_CONTROL_MME_MASK 0x0070u
#define MSI_CONTROL_64BIT (1u << 7)
#define MSI_CONFIG_SIZE DEVICE_IRQ_ROUTE_MSIX_PCI_CONFIG_SIZE
#define MSI_MAX_OFFSET (MSI_CONFIG_SIZE - 12u)

static int msi_address_check(const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address) {
	if(!ops || !address) return -EINVAL;
	if(address->device >= 32u || address->function >= 8u)
		return -EINVAL;
	if(!ops->read_config || !ops->write_config) return -ENOTSUP;
	return 0;
}

static int msi_config_read(const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t *out) {
	if(!out) return -EINVAL;
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	if((uint32_t)offset + width > MSI_CONFIG_SIZE) return -ERANGE;
	uint32_t value = 0;
	int ret = ops->read_config(ops->context, address, offset, width, &value);
	if(ret != 0) return ret;
	if(width == 1u) value &= 0xffu;
	else if(width == 2u) value &= 0xffffu;
	else value &= 0xffffffffu;
	*out = value;
	return 0;
}

static int msi_config_write(const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t value) {
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	if((uint32_t)offset + width > MSI_CONFIG_SIZE) return -ERANGE;
	return ops->write_config(ops->context, address, offset, width, value);
}

int device_irq_route_msi_pci_discover(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		device_irq_route_msi_pci_cap_t *out) {
	int ret = msi_address_check(ops, address);
	if(ret != 0) return ret;
	if(!out) return -EINVAL;

	uint32_t status = 0;
	ret = msi_config_read(ops, address, MSI_CONFIG_STATUS, 2, &status);
	if(ret != 0) return ret;
	if((status & PCI_STATUS_CAPABILITIES) == 0) return -ENOTSUP;

	uint32_t pointer = 0;
	ret = msi_config_read(ops, address, MSI_CONFIG_CAP_PTR, 1, &pointer);
	if(ret != 0) return ret;
	if(pointer == 0) return -ENODEV;

	uint64_t visited[4] = {0, 0, 0, 0};
	for(unsigned step = 0; step < DEVICE_IRQ_ROUTE_MSI_PCI_MAX_CAPS; step++) {
		if(pointer < MSI_CAP_MIN_OFFSET || pointer + MSI_CAP_HEADER_SIZE > MSI_CONFIG_SIZE
				|| (pointer & 3u) != 0)
			return -EIO;
		uint64_t bit = UINT64_C(1) << (pointer & 63u);
		uint64_t *word = &visited[pointer >> 6];
		if((*word & bit) != 0) return -ELOOP;
		*word |= bit;

		uint32_t header = 0;
		ret = msi_config_read(ops, address, (uint16_t)pointer, 2, &header);
		if(ret != 0) return ret;
		uint8_t cap_id = (uint8_t)(header & 0xffu);
		uint8_t next = (uint8_t)((header >> 8) & 0xffu);
		if(cap_id == DEVICE_IRQ_ROUTE_MSI_PCI_CAP_ID) {
			if(pointer > MSI_MAX_OFFSET) return -EIO;
			uint32_t control = 0;
			ret = msi_config_read(ops, address,
				(uint16_t)pointer + MSI_CAP_CONTROL, 2, &control);
			if(ret != 0) return ret;
			bool is_64bit = (control & MSI_CONTROL_64BIT) != 0;
			uint8_t data_offset = is_64bit ? 0x0cu : 0x08u;
			if(pointer + data_offset + 2u > MSI_CONFIG_SIZE)
				return -EIO;
			*out = (device_irq_route_msi_pci_cap_t) {
				.capability_offset = (uint16_t)pointer,
				.message_control = (uint16_t)control,
				.message_data_offset = data_offset,
				.is_64bit = is_64bit,
			};
			return 0;
		}
		if(next == 0) return -ENODEV;
		pointer = next;
	}
	return -ELOOP;
}

static int msi_cap_check(const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		const device_irq_route_msi_pci_cap_t *cap) {
	int ret = msi_address_check(ops, address);
	if(ret != 0) return ret;
	if(!cap || cap->capability_offset < MSI_CAP_MIN_OFFSET
			|| cap->capability_offset > MSI_MAX_OFFSET)
		return -EINVAL;
	uint16_t data_offset = cap->is_64bit ? 0x0cu : 0x08u;
	if(cap->message_data_offset != data_offset) return -EINVAL;
	if((uint32_t)cap->capability_offset + data_offset + 2u > MSI_CONFIG_SIZE)
		return -ERANGE;
	return 0;
}

int device_irq_route_msi_pci_set_enabled(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		const device_irq_route_msi_pci_cap_t *cap, bool enabled,
		bool *out_verified) {
	if(out_verified) *out_verified = false;
	int ret = msi_cap_check(ops, address, cap);
	if(ret != 0) return ret;
	uint16_t offset = (uint16_t)(cap->capability_offset + MSI_CAP_CONTROL);
	uint32_t control = 0;
	ret = msi_config_read(ops, address, offset, 2, &control);
	if(ret != 0) return ret;
	uint32_t wanted = control & ~(MSI_CONTROL_ENABLE | MSI_CONTROL_MME_MASK);
	if(enabled) wanted |= MSI_CONTROL_ENABLE;
	ret = msi_config_write(ops, address, offset, 2, wanted);
	if(ret != 0) return ret;
	uint32_t readback = 0;
	ret = msi_config_read(ops, address, offset, 2, &readback);
	if(ret != 0) return ret;
	bool verified = (readback & MSI_CONTROL_ENABLE)
		== (wanted & MSI_CONTROL_ENABLE);
	if(out_verified) *out_verified = verified;
	return verified ? 0 : -EIO;
}

int device_irq_route_msi_pci_install_masked(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		const device_irq_route_msi_pci_cap_t *cap,
		uint64_t message_address, uint32_t message_data) {
	int ret = msi_cap_check(ops, address, cap);
	if(ret != 0) return ret;
	if((message_address & 3u) != 0 || message_data > 0xffffu)
		return -EINVAL;
	if(!cap->is_64bit && (message_address >> 32) != 0)
		return -ENOTSUP;

	bool verified = false;
	ret = device_irq_route_msi_pci_set_enabled(ops, address, cap, false,
		&verified);
	if(ret != 0 || !verified) return ret != 0 ? ret : -EIO;

	uint16_t base = cap->capability_offset;
	uint32_t low = (uint32_t)message_address;
	uint32_t high = (uint32_t)(message_address >> 32);
	ret = msi_config_write(ops, address, (uint16_t)(base + 4u), 4, low);
	if(ret != 0) return ret;
	if(cap->is_64bit) {
		ret = msi_config_write(ops, address, (uint16_t)(base + 8u), 4,
			high);
		if(ret != 0) return ret;
	}
	ret = msi_config_write(ops, address,
		(uint16_t)(base + cap->message_data_offset), 2, message_data);
	if(ret != 0) return ret;

	uint32_t read_low = 0, read_high = 0, read_data = 0, read_control = 0;
	ret = msi_config_read(ops, address, (uint16_t)(base + 4u), 4,
		&read_low);
	if(ret != 0) return ret;
	if(cap->is_64bit) {
		ret = msi_config_read(ops, address, (uint16_t)(base + 8u), 4,
			&read_high);
		if(ret != 0) return ret;
	}
	ret = msi_config_read(ops, address,
		(uint16_t)(base + cap->message_data_offset), 2, &read_data);
	if(ret != 0) return ret;
	ret = msi_config_read(ops, address,
		(uint16_t)(base + MSI_CAP_CONTROL), 2, &read_control);
	if(ret != 0) return ret;
	if(read_low != low
			|| (cap->is_64bit && read_high != high)
			|| (read_data & 0xffffu) != (message_data & 0xffffu)
			|| (read_control & MSI_CONTROL_ENABLE) != 0)
		return -EIO;
	return 0;
}

int device_irq_route_msi_pci_clear(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		const device_irq_route_msi_pci_cap_t *cap) {
	int ret = msi_cap_check(ops, address, cap);
	if(ret != 0) return ret;
	bool verified = false;
	ret = device_irq_route_msi_pci_set_enabled(ops, address, cap, false,
		&verified);
	if(ret != 0 || !verified) return ret != 0 ? ret : -EIO;
	uint16_t base = cap->capability_offset;
	ret = msi_config_write(ops, address, (uint16_t)(base + 4u), 4, 0);
	if(ret != 0) return ret;
	if(cap->is_64bit) {
		ret = msi_config_write(ops, address, (uint16_t)(base + 8u), 4, 0);
		if(ret != 0) return ret;
	}
	ret = msi_config_write(ops, address,
		(uint16_t)(base + cap->message_data_offset), 2, 0);
	if(ret != 0) return ret;
	uint32_t read_low = 0, read_high = 0, read_data = 0, read_control = 0;
	ret = msi_config_read(ops, address, (uint16_t)(base + 4u), 4,
		&read_low);
	if(ret != 0) return ret;
	if(cap->is_64bit) {
		ret = msi_config_read(ops, address, (uint16_t)(base + 8u), 4,
			&read_high);
		if(ret != 0) return ret;
	}
	ret = msi_config_read(ops, address,
		(uint16_t)(base + cap->message_data_offset), 2, &read_data);
	if(ret != 0) return ret;
	ret = msi_config_read(ops, address,
		(uint16_t)(base + MSI_CAP_CONTROL), 2, &read_control);
	if(ret != 0) return ret;
	if(read_low != 0 || (cap->is_64bit && read_high != 0)
			|| (read_data & 0xffffu) != 0
			|| (read_control & MSI_CONTROL_ENABLE) != 0)
		return -EIO;
	return 0;
}
