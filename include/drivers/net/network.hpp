#pragma once

#include <drivers/pci/pci.hpp>

namespace zero::Drivers::Network {

typedef struct {
	uint8_t data[6];
} MACAddress;

typedef struct Device {
	Fn<int> initialize;
	Fn<int, void *, size_t> send;
	Fn<int, uint32_t &, void **> receive;
	Fn<int, MACAddress &> getMAC;
	Fn<int, MACAddress> setMAC;
	Fn<Pci::DeviceIdentification> retrieveIdent;
	struct Device *next;
} Device;

void registerDevice(Device *netdev);

}	 // namespace zero::Drivers::Network