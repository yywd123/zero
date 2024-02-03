#include <drivers/pci/pci.hpp>

using namespace zero::Drivers;

static bool probe(Pci::Device device) {
	if(device.vendorId != 0x10ec || device.deviceId != 0x8168) return false;

	klogi("rtl8169: found device\n");

	return true;
}

static void remove(Pci::Device device) {
}

static void setPowerState(Pci::Device device, bool sleep) {
}

DRIVER_EXPORT Pci::DriverDescriptor rtl8168{
		.name = "Realtek 8169/8168/8101 Ethernet Adapter",
		.probe = probe,
		.remove = remove,
		.setPowerState = setPowerState,
};