#include <drivers/pci/pci.hpp>

#include <zero/arch/mmio.hpp>
#include <zero/mm/page_allocator.hpp>
#include <zero/mm/utils.hpp>

#include <storage/disk.hpp>

#define MODULE_LOGPREFIX "ahci: "

using namespace zero::Drivers;

/*
 *	参考资料:
 *	https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/serial-ata-ahci-spec-rev1-3-1.pdf
 *	https://wiki.osdev.org/AHCI
 */

enum class PortSignature : uint32_t {
	ATA = 0x00000101,
	ATAPI = 0xeb140101,
	NoDevice = 0xffff0101,
	PortUnused = 0xffffffff
};

enum class FisType : uint8_t {
	REG_H2D = 0x27,
	REG_D2H = 0x34,
	DMA_ACT = 0x39,
	DMA_SETUP = 0x41,
	DATA = 0x46,
	BIST = 0x58,
	PIO_SETUP = 0x5F,
	DEV_BITS = 0xA1
};

typedef struct {
	FisType fisType;

	uint8_t portMultiplier : 4;
	uint8_t reserved0 : 3;
	uint8_t commandControl : 1;

	uint8_t command;
	uint8_t featureLow;

	uint8_t lba0;
	uint8_t lba1;
	uint8_t lba2;
	uint8_t deviceRegister;

	uint8_t lba3;
	uint8_t lba4;
	uint8_t lba5;
	uint8_t featureHigh;

	uint16_t count;
	uint8_t icc;
	uint8_t control;

	uint8_t reserved1[4];
} __packed FISHostToDevice;

typedef struct {
	uint8_t commandFIS[64];
	uint8_t atapiCommand[16];
	uint8_t reserved[48];

	struct {
		void *dataBase;
		uint32_t reserved0;

		uint32_t byteCount : 22;
		uint32_t reserved1 : 9;
		uint32_t interruptOnCompletion : 1;
	} prdtEntries[0];
} CommandTable;

typedef struct {
	uint8_t fisLength : 5;
	uint8_t atapi : 1;
	uint8_t write : 1;
	uint8_t prefetchable : 1;

	uint8_t reset : 1;
	uint8_t bist : 1;
	uint8_t clearBusy : 1;
	uint8_t reserved0 : 1;
	uint8_t portMultiplier : 4;

	uint16_t prdtEntryCount;
	uint32_t prdByteCount;

	CommandTable *commandTable;
	uint32_t reserved1[4];
} __packed CommandHeader;

typedef struct {
	CommandHeader *commandList;
	uintptr_t fisAddress;
	uint32_t interruptStatus;
	uint32_t interruptEnable;
	union {
		uint32_t command;
		uint32_t status;
	};
	uint32_t reserved0;
	uint32_t taskFileData;
	PortSignature signature;
	uint32_t sataStatus;
	uint32_t sataControl;
	uint32_t sataError;
	uint32_t sataActive;
	volatile uint32_t commandIssue;
	uint32_t sataNotification;
	uint32_t fisSwitchControl;
	uint32_t deviceSleep;
	uint32_t reserved1[10];
	uint32_t vendorSpecific[4];
} __packed AHCIPort;

typedef struct {
	struct {
		uint32_t capabilities0;
		uint32_t globalHostControl;
		uint32_t interruptStatus;
		uint32_t portsImplemented;
		uint32_t version;
		uint32_t cccControl;
		uint32_t cccPorts;
		uint32_t emLocation;
		uint32_t emControl;
		uint32_t capabilities1;
		uint32_t unused;
	} control;
	uint8_t reserved[0x74];
	uint8_t vendorSpecific[0x60];
	AHCIPort ports[32];
} __packed HBARegisters;

static Arch::MMIOLayout<HBARegisters> mmio;
static Memory::PageBuffer<uint8_t, 0x4a> ahciPortBase;

#define SATA_PORT(disk) ((volatile AHCIPort *)((disk)->diskPrivate))

typedef struct {
	uint16_t unused0[10];
	uint8_t serial[20];
	uint16_t unused1[3];
	uint8_t firmwareRevision[8];
	uint8_t model[40];
	uint16_t unused2[13];
	uint32_t lbaSectors;
	uint16_t unused3[38];
	uint64_t lba48Sectors;
} ATAIdentifyPacket;

static void setCommandEngineStatus(volatile AHCIPort *port, bool enable) {
	if(enable) {
		while(port->status & BIT(15))
			;
		port->command |= BIT(0) | BIT(4);
	} else {
		port->command &= BIT(0) | BIT(4);

		while(port->status & (BIT(0) | BIT(4)))
			;
	}
}

static uint8_t
getCommandSlot(volatile AHCIPort *port) {
	uint32_t slots = port->sataActive | port->commandIssue;
	uint8_t slotCount = (mmio->control.capabilities0 & 0x1f00) >> 8;

	_iter(slotCount) {
		if(slots & 1) return i;
		slots >>= 1;
	}

	return 0xff;
}

static void rebasePort(volatile AHCIPort *port, uint8_t index) {
	setCommandEngineStatus(port, false);

	port->commandList = (CommandHeader *)(ahciPortBase.ptr() + (index << 10));
	port->fisAddress = (uintptr_t)(ahciPortBase.ptr() + (32 << 10) + (index << 8));

	CommandHeader *p = port->commandList;
	_iter(32) {
		p->prdtEntryCount = 8;
		p->commandTable = (CommandTable *)(ahciPortBase.ptr() + (40 << 10) + (index << 13) + (i << 8));
	}

	setCommandEngineStatus(port, true);
}

static Memory::PageBuffer<ATAIdentifyPacket, 1> ataGetIdentifyPacket(volatile AHCIPort *port) {
	volatile CommandHeader *cmdHeader = (volatile CommandHeader *)port->commandList;
	volatile CommandTable *cmdTable = (volatile CommandTable *)cmdHeader->commandTable;

	if(cmdTable == nullptr || !cmdHeader->prdtEntryCount) {
		klogf("ataGetIdentifyPacket: could not retrieve identify packet");
		loop;
	}

	volatile FISHostToDevice *fis = (FISHostToDevice *)cmdTable->commandFIS;
	Memory::PageBuffer<ATAIdentifyPacket, 1> packetBuffer;

	cmdHeader->write = 0;
	cmdHeader->clearBusy = 1;
	cmdHeader->fisLength = sizeof(FISHostToDevice) / sizeof(uint32_t);

	packetBuffer.initialize();
	packetBuffer.clear();

	cmdTable->prdtEntries[0].dataBase = (void *)packetBuffer.ptr();
	cmdTable->prdtEntries[0].byteCount = 0x200 - 1;

	__builtin_memset((void *)fis, 0, sizeof(FISHostToDevice));
	fis->fisType = FisType::REG_H2D;
	fis->commandControl = 1;
	fis->command = 0xec;

	port->commandIssue = 1;

	while(port->commandIssue)
		;

	return packetBuffer;
}

class SataDisk : public Storage::Disk {
public:
	SataDisk(void *port, uint8_t index) {
		this->diskPrivate = port;
		MMIO_REMAP(SATA_PORT(this)->commandList, SATA_PORT(this)->commandList, 1, true);
		MMIO_REMAP(SATA_PORT(this)->commandList->commandTable, SATA_PORT(this)->commandList->commandTable, 1, true);
		rebasePort(SATA_PORT(this), index);
	}

	int read(uint64_t beginSector, uint64_t count, void **buffer) {
		getCommandSlot(SATA_PORT(this));
		return 0;
	}

	int write(void *data, size_t size) {
		return 0;
	}

	Info getDiskInfo() {
		auto identifyPacket = ataGetIdentifyPacket(SATA_PORT(this));
		bool lba48Support = identifyPacket->lba48Sectors != 0;
		uint64_t sectorCount = lba48Support ? identifyPacket->lba48Sectors : identifyPacket->lbaSectors;
		return Info{
				.flags = addFlag(DISK_SUPPORT_LBA48, lba48Support),
				.size = sectorCount << 9,
		};
	}
};

static bool probe(Pci::Device device) {
	if(device.classCode != 1 || device.subClass != 6 || device.progIf != 1) return false;
	if(mmio.getPhysicalAddress()) {
		//	目前只支持单个ahci控制器 如果找到更多的就跳过
		return true;
	}

	mdebug("found device");

	uint16_t cmd = device.inw(0x4);
	cmd |= BIT(1) | BIT(2);
	cmd &= ~BIT(10);
	device.outw(0x4, cmd);

	uint32_t abar = device.inl(0x24);
	mmio = Arch::MMIOLayout<HBARegisters>(abar & ~0xf);
	mmio.mapTo(mmio.getPhysicalAddress(), 1, checkFlag(abar, BIT(3)));
	mmio->control.globalHostControl |= BIT(31);

	ahciPortBase.initialize();
	ahciPortBase.clear();
	uint32_t portsImplemented = mmio->control.portsImplemented;
	_iter(32) {
		if(portsImplemented & BIT(i)) {
			switch(mmio->ports[i].signature) {
				case PortSignature::ATA: {
					mdebug("\t* port%u: Hard drive", i);
					mdebug("\t\t  sata_status=%b", mmio->ports[i].sataStatus);
					Storage::registerDisk(new SataDisk((void *)&mmio->ports[i], i));
				} break;
				case PortSignature::ATAPI: {
					mdebug("\t* port%u: CD/DVD", i);
					mdebug("\t\t  sata_status=%b", mmio->ports[i].sataStatus);
				} break;
				case PortSignature::NoDevice: {
					mdebug("\t* port%u: No device", i);
					mdebug("\t\t  sata_status=%b", mmio->ports[i].sataStatus);
				} break;
				case PortSignature::PortUnused:
					break;
				default:
					mdebug("\t* port%u: Unknown device, signature is [%08x]", i, mmio->ports[i].signature);
			}
		}
	}

	return true;
}

DRIVER_EXPORT Pci::DriverDescriptor ahci{
		.name = "Generic SATA AHCI Controller",
		.probe = probe,
};