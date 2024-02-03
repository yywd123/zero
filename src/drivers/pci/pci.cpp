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
	_iter(avaliableDriverCount) {
		drivers[i].name = relocatePointer(drivers[i].name);
		drivers[i].probe = relocatePointer(drivers[i].probe);
		drivers[i].remove = relocatePointer(drivers[i].remove);
		drivers[i].setPowerState = relocatePointer(drivers[i].setPowerState);
	}
}

void scanPciBus(uint8_t bus) {
	__iter(dev, 32) {
		__iter(func, 8) {
			Device device(bus, dev, func);
			if(device.refreshDeviceInfo()) {
				_iter(avaliableDriverCount) {
					if(drivers[i].probe(device)) goto ok;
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