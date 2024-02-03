#pragma once

#include <zero/arch/asm_helpers.hpp>

#define DRIVER_EXPORT __attr(section(".pcidrv"), used) volatile

namespace zero::Drivers::Pci {
typedef struct Device {
	uint16_t vendorId;
	uint16_t deviceId;
	uint8_t classCode;
	uint8_t subClass;
	uint16_t pad;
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
		this->vendorId = this->inw(0);
		if(this->vendorId == 0xffff) return false;

		this->deviceId = this->inw(2);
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

	bool operator==(const Device &device) const {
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