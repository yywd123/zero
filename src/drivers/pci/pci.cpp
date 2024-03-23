#include <drivers/pci/pci.hpp>

namespace zero::Drivers::Pci {

static DriverDescriptor *drivers = nullptr;
static uint32_t avaliableDriverCount = 0;

void initialize() {
	uintptr_t start, end;
	getAddressFromSymbol(start, "__pci_drivers");
	getAddressFromSymbol(end, "__pci_drivers_end");
	avaliableDriverCount = (uint32_t)(end - start) / sizeof(DriverDescriptor);
	drivers = (DriverDescriptor *)start;

	scanPciBus(0);
	klogd("pci: bus scanning completed");
}

void scanPciBus(uint8_t bus) {
	__iter(dev, 32) {
		__iter(func, 8) {
			Device device(bus, dev, func);
			if(device.refreshDeviceInfo()) {
				klogd("pci: found device [%02x:%02x.%1x - %04x:%04x]", bus, dev, func, device.ident.vendorId, device.ident.deviceId);
				_iter(avaliableDriverCount) {
					if(drivers[i].probe(device)) {
						klogi("pci: detected device [%s]", drivers[i].name);
						goto ok;
					}
				}
				if(device.classCode == 0x6 && (device.subClass == 0x4 || device.subClass == 0x9)) {
					scanPciBus(device.inb(0x19));
				}
			ok:;
			}
		}
	}
}

}	 // namespace zero::Drivers::Pci