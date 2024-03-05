#include <net/network.hpp>

namespace zero::Network {

static Device deviceList{};

void registerDevice(Device *netdev) {
	Device *dev = &deviceList;

	while(dev->next) dev = dev->next;

	dev->next = netdev;
}

}	 // namespace zero::Network