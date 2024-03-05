#pragma once

namespace zero::Storage {

class Disk {
public:
	int read(uint64_t beginSector, uint64_t count, void **buffer);
	int write(void *data, size_t size);
	void *getDiskInfo();

	void *diskPrivate;
};

void registerDisk(Disk disk);

}	 // namespace zero::Storage