#pragma once

#define LIGHTEFI_DECLAREA 1

#include <type_traits>

#include <utils/string.hpp>
#include <utils/guid.hpp>

//	基础定义

#define EFI_SPECIFICATION_MAJOR_REVISION 2
#define EFI_SPECIFICATION_MINOR_REVISION 100

#define EFIAPI __attribute__((ms_abi))

#define EFIMAKEERR(a) (a | BIT(63))
#define EFI_ERROR(a) (a & BIT(63))

#define EFI_SUCCESS 0
#define EFI_LOAD_ERROR EFIMAKEERR(1)
#define EFI_INVALID_PARAMETER EFIMAKEERR(2)
#define EFI_UNSUPPORTED EFIMAKEERR(3)
#define EFI_BAD_BUFFER_SIZE EFIMAKEERR(4)
#define EFI_BUFFER_TOO_SMALL EFIMAKEERR(5)
#define EFI_NOT_READY EFIMAKEERR(6)
#define EFI_DEVICE_ERROR EFIMAKEERR(7)
#define EFI_WRITE_PROTECTED EFIMAKEERR(8)
#define EFI_OUT_OF_RESOURCES EFIMAKEERR(9)
#define EFI_VOLUME_CORRUPTED EFIMAKEERR(10)
#define EFI_VOLUME_FULL EFIMAKEERR(11)
#define EFI_NO_MEDIA EFIMAKEERR(12)
#define EFI_MEDIA_CHANGED EFIMAKEERR(13)
#define EFI_NOT_FOUND EFIMAKEERR(14)
#define EFI_ACCESS_DENIED EFIMAKEERR(15)
#define EFI_NO_RESPONSE EFIMAKEERR(16)
#define EFI_NO_MAPPING EFIMAKEERR(17)
#define EFI_TIMEOUT EFIMAKEERR(18)
#define EFI_NOT_STARTED EFIMAKEERR(19)
#define EFI_ALREADY_STARTED EFIMAKEERR(20)
#define EFI_ABORTED EFIMAKEERR(21)
#define EFI_ICMP_ERROR EFIMAKEERR(22)
#define EFI_TFTP_ERROR EFIMAKEERR(23)
#define EFI_PROTOCOL_ERROR EFIMAKEERR(24)
#define EFI_INCOMPATIBLE_VERSION EFIMAKEERR(25)
#define EFI_SECURITY_VIOLATION EFIMAKEERR(26)
#define EFI_CRC_ERROR EFIMAKEERR(27)
#define EFI_END_OF_MEDIA EFIMAKEERR(28)
#define EFI_END_OF_FILE EFIMAKEERR(31)
#define EFI_INVALID_LANGUAGE EFIMAKEERR(32)
#define EFI_COMPROMISED_DATA EFIMAKEERR(33)

#define EFI_WARN_UNKOWN_GLYPH (1)
#define EFI_WARN_DELETE_FAILURE (2)
#define EFI_WARN_WRITE_FAILURE (3)
#define EFI_WARN_BUFFER_TOO_SMALL (4)

namespace LightEfi {

typedef void *Handle;
typedef uint64_t Status;

}	 // namespace LightEfi

#include <light-efi/devpath.hpp>

namespace LightEfi {
namespace Memory {

typedef enum class AllocationType {
	AllocateAnyPages,
	AllocateMaxAddress,
	AllocateAddress,
	MaxAllocateType
} AllocationType;

enum class Type : uint32_t {
	ReservedMemoryType,
	LoaderCode,
	LoaderData,
	BootServicesCode,
	BootServicesData,
	RuntimeServicesCode,
	RuntimeServicesData,
	ConventionalMemory,
	UnusableMemory,
	ACPIReclaimMemory,
	ACPIMemoryNVS,
	MemoryMappedIO,
	MemoryMappedIOPortSpace,
	PalCode,
	PersistentMemory,
	MaxMemoryType
};

typedef struct {
	Type type;
	uint32_t pad;
	uintptr_t physicalStart;
	uintptr_t virtualStart;
	uint64_t pageCount;
	uint64_t attribute;

	uint64_t reserved;
} MemoryDescriptor;

typedef Status(EFIAPI *AllocatePages)(AllocationType type,
																			Type memoryType, uint64_t pageCount,
																			void **memory);
typedef Status(EFIAPI *FreePages)(void *p, uint64_t pageCount);
typedef Status(EFIAPI *GetMemoryMap)(uint64_t *memoryMapSize,
																		 MemoryDescriptor *memoryMap,
																		 uint64_t *mapKey, uint64_t *descriptorSize,
																		 uint32_t *descriptorVersion);
typedef Status(EFIAPI *AllocatePool)(Type poolType, size_t size,
																		 void **buffer);
typedef Status(EFIAPI *FreePool)(void *p);

typedef Status(EFIAPI *SetVituralMemoryMap)(uint64_t memoryMapSize,
																						uint64_t descriptorSize,
																						uint32_t descriptorVersion,
																						MemoryDescriptor *virtualMap);

typedef enum class RuntimePointerType {
	OptionalPointer,
	InternalFunction,
	InternalPointer
} RuntimePointerType;

typedef Status(EFIAPI *ConvertRuntimePointer)(RuntimePointerType type,
																							void **address);

typedef void(EFIAPI *Memcpy)(void *dest, void *src, size_t size);
typedef void(EFIAPI *Memset)(void *buf, size_t size, uint8_t value);

}	 // namespace Memory

namespace Event {

typedef uint64_t TaskPriorityLevel;
typedef void *Event;

#define TPL_APPLICATION (4)
#define TPL_CALLBACK (8)
#define TPL_NOTIFY (16)
#define TPL_HIGH_LEVEL (31)

typedef TaskPriorityLevel(EFIAPI *RaiseTaskPriorityLevel)(
		TaskPriorityLevel tpl);
typedef void(EFIAPI *RestoreTaskPriorityLevel)(TaskPriorityLevel tpl);

#define EVT_TIMER BIT(31)
#define EVT_RUNTIME BIT(30)
#define EVT_RUNTIME_CONTEXT BIT(29)
#define EVT_NOTIFY_SIGNAL BIT(9)
#define EVT_NOTIFY_WAIT BIT(8)

#define EVT_SIGNAL_EXIT_BOOT_SERVICES (EVT_NOTIFY_SIGNAL | 1)
#define EVT_SIGNAL_VIRTUAL_ADDRESS_CHANGE (EVT_RUNTIME | EVT_RUNTIME_CONTEXT | EVT_NOTIFY_SIGNAL | 2)

typedef enum class TimerDelayType {
	Cancel,
	Periodic,
	Relative,
	MaxType
} TimerDelayType;

typedef void(EFIAPI *EventCallback)(Event event, void *context);
typedef Status(EFIAPI *CreateEvent)(uint32_t type, TaskPriorityLevel tpl,
																		EventCallback callback, void *context,
																		Event *outEvent);

typedef Status(EFIAPI *SetTimer)(Event event, TimerDelayType type,
																 uint64_t triggerTime);
typedef Status(EFIAPI *SignalEvent)(Event event);
typedef Status(EFIAPI *WaitForEvent)(uint64_t eventCount, Event *eventList,
																		 uint64_t *signaledEventIndex);
typedef Status(EFIAPI *CloseEvent)(Event event);
typedef Status(EFIAPI *CheckEvent)(Event event);
typedef Status(EFIAPI *CreateEventEx)(uint32_t type,
																			TaskPriorityLevel notifyTpl,
																			EventCallback callback,
																			void *notifyContext, Guid eventGroup,
																			Event *event);
}	 // namespace Event

enum class InterfaceType { NativeInterface };

enum class ProtocolSearchType {
	AllHandles,
	ByRegisterNotify,
	ByProtocol
};

typedef Status(EFIAPI *InstallProtocolInterface)(Handle *Handle,
																								 Guid *protocolGuid,
																								 InterfaceType type,
																								 void *interface);
typedef Status(EFIAPI *ReinstallProtocolInterface)(Handle handle,
																									 Guid *protocolGuid,
																									 void *oldInterface,
																									 void *newInterface);
typedef Status(EFIAPI *UninstallProtocolInterface)(Handle handle,
																									 Guid *protocolGuid,
																									 void *interface);
typedef Status(EFIAPI *HandleProtocol)(Handle handle, Guid *protocolGuid,
																			 void **Interface);
typedef Status(EFIAPI *RegisterProtocolNotify)(Guid *protocolGuid,
																							 Event::Event event,
																							 void **registration);
typedef Status(EFIAPI *LocateHandle)(ProtocolSearchType searchType,
																		 Guid *protocolGuid, void *searchKey,
																		 uint64_t *bufferSize, Handle *buffer);
typedef Status(EFIAPI *LocateDevicePath)(Guid *protocolGuid,
																				 DevicePath **devicePath,
																				 Handle *device);
typedef Status(EFIAPI *InstallConfigurationTable)(Guid *vendorGuid,
																									void *table);

typedef Status(EFIAPI *LoadImage)(bool bootPolicy, Handle parentImageHandle,
																	DevicePath *imagePath, void *sourceBuffer,
																	uint64_t sourceSize, Handle *newImageHandle);
typedef Status(EFIAPI *StartImage)(Handle imageHandle, uint64_t *exitDataSize,
																	 const char16_t **exitData);
typedef Status(EFIAPI *Exit)(Handle imageHandle, Status status,
														 uint64_t exitDataSize, const char16_t *exitData);
typedef Status(EFIAPI *ImageUnload)(Handle imageHandle);
typedef Status(EFIAPI *ExitBootServices)(Handle imageHandle, uint64_t mapKey);

typedef Status(EFIAPI *GetNextMonotonicCount)(uint64_t *count);
typedef Status(EFIAPI *GetNextHighMonotonicCount)(uint32_t *count);

typedef Status(EFIAPI *Stall)(uint64_t microseconds);
typedef Status(EFIAPI *SetWatchdogTimer)(uint64_t timeout,
																				 uint64_t watchdogCode,
																				 uint64_t dataSize,
																				 const char16_t *watchdogData);

typedef Status(EFIAPI *ConnectController)(Handle controllerHandle,
																					Handle *driverImageHandle,
																					DevicePath *remainingDevicePath,
																					bool recursive);
typedef Status(EFIAPI *DisconnectController)(Handle controllerHandle,
																						 Handle driverImageHandle,
																						 Handle childHandle);

#define EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL BIT(0)
#define EFI_OPEN_PROTOCOL_GET_PROTOCOL BIT(1)
#define EFI_OPEN_PROTOCOL_TEST_PROTOCOL BIT(2)
#define EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER BIT(3)
#define EFI_OPEN_PROTOCOL_BY_DRIVER BIT(4)
#define EFI_OPEN_PROTOCOL_EXCLUSIVE BIT(5)

typedef Status(EFIAPI *OpenProtocol)(Handle handle, Guid *protocolGuid,
																		 void **interface, Handle agentHandle,
																		 Handle controllerHandle,
																		 uint32_t attributes);
typedef Status(EFIAPI *CloseProtocol)(Handle handle, Guid *protocolGuid,
																			Handle agentHandle,
																			Handle controllerHandle);

typedef struct {
	Handle gentHandle;
	Handle ontrollerHandle;
	uint32_t attributes;
	uint32_t openCount;
} ProtocolInfomation;

typedef Status(EFIAPI *OpenProtocolInfomation)(
		Handle handle, Guid *protocolGuid, ProtocolInfomation **infomationList,
		uint64_t *listLength);
typedef Status(EFIAPI *ProtocolsPerHandle)(Handle handle, Guid ***protocolList,
																					 uint64_t *listLength);
typedef Status(EFIAPI *LocateHandleBuffer)(ProtocolSearchType searchType,
																					 Guid *protocolGuid, void *searchKey,
																					 uint64_t *listLength,
																					 Handle **handleList);
typedef Status(EFIAPI *LocateProtocol)(Guid *protocolGuid, void *registration,
																			 void **interface);
typedef Status(EFIAPI *InstallMultipleProtocolInterfaces)(Handle *handle, ...);
typedef Status(EFIAPI *UninstallMultipleProtocolInterfaces)(Handle handle, ...);

typedef Status(EFIAPI *CalculateCrc32)(void *data, uint64_t dataSize,
																			 uint32_t *crc32);

typedef struct {
	uint16_t year;	 // 1998 - 20XX
	uint8_t month;	 // 1 - 12
	uint8_t day;		 // 1 - 31
	uint8_t hour;		 // 0 - 23
	uint8_t minute;	 // 0 - 59
	uint8_t second;	 // 0 - 59
	uint8_t pad1;
	uint32_t nanosecond;	// 0 - 999,999,999
	int16_t timeZone;			// -1440 to 1440 or 2047
	uint8_t daylight;
	uint8_t pad2;
} Time;

typedef struct {
	uint32_t resolution;	// 1e-6 parts per million
	uint32_t accuracy;		// hertz
	bool setsToZero;			// Set clears sub-second time
} TimeCapabilities;

typedef Status(EFIAPI *GetTime)(Time *time, TimeCapabilities *capabilities);
typedef Status(EFIAPI *SetTime)(Time *time);
typedef Status(EFIAPI *GetWakeupTime)(bool *enabled, bool *pending, Time *time);
typedef Status(EFIAPI *SetWakeupTime)(bool rnable, Time *time);

#define EFI_GLOBAL_VARIABLE_GUID                     \
	{                                                  \
		0x8BE4DF61, 0x93CA, 0x11d2, {                    \
			0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C \
		}                                                \
	}

#define EFI_VARIABLE_NON_VOLATILE BIT(0)
#define EFI_VARIABLE_BOOTSERVICE_ACCESS BIT(1)
#define EFI_VARIABLE_RUNTIME_ACCESS BIT(2)
#define EFI_VARIABLE_HARDWARE_ERROR_RECORD BIT(3)
#define EFI_VARIABLE_AUTHENTICATED_WRITE_ACCESS BIT(4)
#define EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS BIT(5)
#define EFI_VARIABLE_APPEND_WRITE BIT(6)

#define EFI_MAXIMUM_VARIABLE_SIZE 1024;

typedef Status(EFIAPI *GetVariable)(const char16_t *variableName,
																		Guid *vendorGuid, uint32_t *attributes,
																		uint64_t *dataSize, void *data);
typedef Status(EFIAPI *GetNextVariableName)(uint64_t *variableNameSize,
																						const char16_t *variableName,
																						Guid *vendorGuid);
typedef Status(EFIAPI *SetVariable)(const char16_t *variableName,
																		Guid *vendorGuid, uint32_t attributes,
																		uint64_t dataSize, void *data);

typedef enum class ResetType { Cold,
															 Warm,
															 Shutdown } ResetType;

typedef Status(EFIAPI *ResetSystem)(ResetType type, Status resetStatus,
																		uint64_t dataSize,
																		const char16_t *resetData);

typedef struct {
	uint64_t length;
	union {
		uintptr_t dataBlock;
		uintptr_t continuationPointer;
	} unionBlock;
} CapsuleBlockDescriptor;

typedef struct {
	Guid capsuleGuid;
	uint32_t headerSize;
	uint32_t flags;
	uint32_t capsuleImageSize;
} CapsuleHeader;

#define CAPSULE_FLAGS_PERSIST_ACROSS_RESET BIT(16)
#define CAPSULE_FLAGS_POPULATE_SYSTEM_TABLE BIT(17)
#define CAPSULE_FLAGS_INITIATE_RESET BIT(18)

typedef Status(EFIAPI *UpdateCapsule)(CapsuleHeader **capsuleHeaderList,
																			uint64_t listLength,
																			uintptr_t scatterGatherList);
typedef Status(EFIAPI *QueryCapsuleCapabilities)(
		CapsuleHeader **capsuleHeaderList, uint64_t listLength,
		uint64_t *maximumCapsuleSize, ResetType *requiredResetType);
typedef Status(EFIAPI *QueryVariableInfo)(
		uint32_t attributes, uint64_t *maximumVariableStorageSize,
		uint64_t *remainingVariableStorageSize, uint64_t *maximumVariableSize);

}	 // namespace LightEfi

#include <light-efi/eficon.hpp>

namespace LightEfi {

#define EFI_TABLE_REVISION ((EFI_SPECIFICATION_MAJOR_REVISION << 16) | EFI_SPECIFICATION_MINOR_REVISION)
#define EFI_BOOT_SERVICES_SIGNATURE (0x56524553544f4f42)
#define EFI_RUNTIME_SERVICES_SIGNATURE (0x56524553544e5552)
#define EFI_SYSTEM_TABLE_SIGNATURE (0x5453595320494249)

typedef struct __TableHeader {
	uint64_t signature;
	uint32_t revision;
	uint32_t headerSize;
	uint32_t crc32;
	uint32_t reserved;

	bool checkSignature(uint64_t signature_) {
		return this->signature == signature_;
	}

	uint32_t getRevision() {
		return this->revision;
	}
} __TableHeader;

typedef struct BootServices : public __TableHeader {
	//	兼容efi1.0+(revision>=0x00010000)

	Event::RaiseTaskPriorityLevel raiseTaskPriorityLevel;
	Event::RestoreTaskPriorityLevel restoreTaskPriorityLevel;

	Memory::AllocatePages allocatePages;
	Memory::FreePages freePages;
	Memory::GetMemoryMap getMemoryMap;
	Memory::AllocatePool allocatePool;
	Memory::FreePool freePool;

	Event::CreateEvent createEvent;
	Event::SetTimer setTimer;
	Event::WaitForEvent waitForEvent;
	Event::SignalEvent signalEvent;
	Event::CloseEvent closeEvent;
	Event::CheckEvent checkEvent;

	InstallProtocolInterface installProtocolInterface;
	ReinstallProtocolInterface reinstallProtocolInterface;
	UninstallProtocolInterface uninstallProtocolInterface;
	HandleProtocol handleProtocol;
	Handle reserved;
	RegisterProtocolNotify registerProtocolNotify;
	LocateHandle locateHandle;
	LocateDevicePath locateDevicePath;
	InstallConfigurationTable installConfigurationTable;

	LoadImage loadImage;
	StartImage startImage;
	Exit exit;
	ImageUnload unloadImage;
	ExitBootServices exitBootServices;

	GetNextMonotonicCount getNextMonotonicCount;
	Stall stall;
	SetWatchdogTimer setWatchdogTimer;

	//	兼容efi1.1+(revision>=0x00010010)

	ConnectController connectController;
	DisconnectController disconnectController;

	OpenProtocol openProtocol;
	CloseProtocol closeProtocol;
	OpenProtocolInfomation openProtocolInformation;

	ProtocolsPerHandle protocolsPerHandle;
	LocateHandleBuffer locateHandleBuffer;
	LocateProtocol locateProtocol;
	InstallMultipleProtocolInterfaces installMultipleProtocolInterfaces;
	UninstallMultipleProtocolInterfaces uninstallMultipleProtocolInterfaces;

	CalculateCrc32 calculateCrc32;

	Memory::Memcpy memcpy;
	Memory::Memset memset;

	//	兼容uefi2.0+(revision>=0x00020000)

	Event::CreateEventEx createEventEx;
} BootServices;

typedef struct RuntimeServices : public __TableHeader {
	GetTime getTime;
	SetTime setTime;
	GetWakeupTime getWakeupTime;
	SetWakeupTime setWakeupTime;

	Memory::SetVituralMemoryMap setVirtualAddressMap;
	Memory::ConvertRuntimePointer convertPointer;

	GetVariable getVariable;
	GetNextVariableName getNextVariableName;
	SetVariable setVariable;

	GetNextHighMonotonicCount getNextHighMonotonicCount;
	ResetSystem resetSystem;

	//	兼容uefi2.0+(revision>=0x00020000)

	UpdateCapsule updateCapsule;
	QueryCapsuleCapabilities queryCapsuleCapabilities;
	QueryVariableInfo queryVariableInfo;
} RuntimeServices;

typedef struct ConfigurationTables {
	uint64_t tableEntryCount;
	struct {
		Guid guid;
		void *table;
	} *tables;

	template<typename T>
	T *findTable(Guid guid) {
		for(uint64_t i = 0; i < tableEntryCount; ++i) {
			if(tables[i].guid == guid)
				return (T *)tables[i].table;
		}
		return nullptr;
	}

} __packed ConfigurationTables;

typedef struct SystemTable : public __TableHeader {
	const char16_t *firmwareVendor;
	uint32_t firmwareRevision;

	Handle stdinHandle;
	SimpleTextInputProtocol *stdin;

	Handle stdoutHandle;
	SimpleTextOutputProtocol *stdout;

	Handle stderrHandle;
	SimpleTextOutputProtocol *stderr;

	RuntimeServices *runtimeServices;
	BootServices *bootServices;

	ConfigurationTables configurationTables;
} SystemTable;

}	 // namespace LightEfi

#include <light-efi/protocol.hpp>

#undef LIGHTEFI_DECLAREA