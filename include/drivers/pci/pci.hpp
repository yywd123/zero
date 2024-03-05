#pragma once

#include <zero/arch/asm_helpers.hpp>

#define DRIVER_EXPORT __attr(section(".pcidrv"), used) volatile
#define PCI_IDENT(vendor, device) \
	{ 0x##vendor, 0x##device }

namespace zero::Drivers::Pci {
enum class BARType {
	MMIO = 0,
	IO = 1
};

typedef struct DeviceIdentification {
	uint16_t vendorId;
	uint16_t deviceId;

	bool operator==(struct DeviceIdentification ident) {
		return this->vendorId == ident.vendorId && this->deviceId == ident.deviceId;
	}
} __packed DeviceIdentification;

typedef struct Device {
	DeviceIdentification ident;
	uint8_t classCode;
	uint8_t subClass;
	uint8_t progIf;
	uint8_t pad;
	union {
		uint32_t raw;
		struct {
			uint8_t reserved0;
			uint8_t func : 3;
			uint8_t slot : 5;
			uint8_t bus;
			uint8_t reserved1;
		};
	} info;

	Device(uint8_t bus_, uint8_t slot_, uint8_t func_) {
		this->info.bus = bus_;
		this->info.slot = slot_;
		this->info.func = func_;
	}

	/**
	 * @brief 刷新指定pci设备的信息(应在每次创建Device实例后调用至少一次)
	 * @return 该pci设备是否存在
	 */
	bool refreshDeviceInfo() {
		this->ident.vendorId = this->inw(0);
		if(this->ident.vendorId == 0xffff) return false;

		this->ident.deviceId = this->inw(2);

		this->progIf = this->inb(9);
		this->subClass = this->inb(10);
		this->classCode = this->inb(11);
		return true;
	}

	uint32_t getAddress(uint8_t reg) {
		return BIT(31) | this->info.raw | (reg & ~0b11);
	}

	void outb(uint8_t reg, uint8_t value) {
		AsmHelper::outl(0xcf8, this->getAddress(reg));
		AsmHelper::outb(0xcfc + (reg & 0b11), value);
	}

	void outw(uint8_t reg, uint16_t value) {
		AsmHelper::outl(0xcf8, this->getAddress(reg));
		AsmHelper::outw(0xcfc + (reg & 0b10), value);
	}

	void outl(uint8_t reg, uint32_t value) {
		AsmHelper::outl(0xcf8, this->getAddress(reg));
		AsmHelper::outl(0xcfc, value);
	}

	uint8_t inb(uint8_t reg) {
		AsmHelper::outl(0xcf8, this->getAddress(reg));
		return AsmHelper::inb(0xcfc + (reg & 0b11));
	}

	uint16_t inw(uint8_t reg) {
		AsmHelper::outl(0xcf8, this->getAddress(reg));
		return AsmHelper::inw(0xcfc + (reg & 0b10));
	}

	uint32_t inl(uint8_t reg) {
		AsmHelper::outl(0xcf8, this->getAddress(reg));
		return AsmHelper::inl(0xcfc);
	}

	uint32_t getBaseAddress(BARType type) {
		uint8_t barCount = this->inb(0xe) == 0 ? 6 : 2;
		_iter(barCount) {
			uint32_t bar = this->inl(0x10 + i * 4);
			if(bar != 0 && (bar & BIT(0)) == (uint32_t)type) return bar & ~BIT(0);
		}

		return 0;
	}

	bool
	operator==(const Device &device) const {
		return device.info.raw == this->info.raw;
	}
} __packed Device;

typedef struct {
	const char *name;

	Fn<bool, Pci::Device> probe;
	Fn<void, Pci::Device> remove;
	Fn<void, Pci::Device, bool> setPowerState;
} DriverDescriptor;

void initialize();
void scanPciBus(uint8_t bus);

}	 // namespace zero::Drivers::Pci