#include <storage/disk.hpp>

#include <utils/list.hpp>

namespace zero::Storage {

static StaticList<Disk, 128> diskList;
static uint16_t diskIndex = 0;

void registerDisk(Disk disk) {
	if(unlikely(diskList.capacity() == 0)) {
		diskList.initialize();
	}

	diskList.set(diskIndex++, disk);
}

}	 // namespace zero::Storage