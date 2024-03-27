#include <storage/disk.hpp>

#include <utils/vector.hpp>

namespace zero::Storage {

static std::vector<Disk *> *diskList = nullptr;

void registerDisk(Disk *disk) {
	if(unlikely(diskList == nullptr)) {
		diskList = new std::vector<Disk *>();
	}

	diskList->push_back(disk);
}

void listDisk() {
	klogd("stroage: listing avaliable disks...");
	for(auto disk : *diskList) {
		auto info = disk->getDiskInfo();
		klogd("storage: disk[flags=0x%x,size=%lluMB]", info.flags, info.size / 1024 / 1024);
	}
}

}	 // namespace zero::Storage