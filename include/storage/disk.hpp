#pragma once

#define DISK_SUPPORT_LBA48 BIT(0)

namespace zero::Storage {

class Disk {
public:
	typedef struct {
		uint64_t flags;
		uint64_t size;
	} Info;

	virtual int read(uint64_t beginSector, uint64_t count, void **buffer) = 0;
	virtual int write(void *data, size_t size) = 0;
	virtual Info getDiskInfo() = 0;

	void *diskPrivate;
};

void registerDisk(Disk *disk);
void listDisk();

}	 // namespace zero::Storage