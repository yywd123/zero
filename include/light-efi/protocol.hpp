#pragma once

#ifndef LIGHTEFI_DECLAREA
#error 请勿单独include这个头文件 请使用efi.hpp代替
#endif

namespace LightEfi::Protocol {

#define EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID              \
	{                                                    \
		0x9042a9de, 0x23dc, 0x4a38,                        \
		{ 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } \
	}

typedef struct {
	uint32_t RedMask;
	uint32_t GreenMask;
	uint32_t BlueMask;
	uint32_t ReservedMask;
} GopPixelBitMask;

typedef enum {
	PixelRedGreenBlueReserved8BitPerColor,
	PixelBlueGreenRedReserved8BitPerColor,
	PixelBitMask,
	PixelBltOnly,
	PixelFormatMax
} GopPixelFormat;

typedef struct {
	uint32_t version;
	uint32_t horizontalResolution;
	uint32_t verticalResolution;
	GopPixelFormat pixelFormat;
	GopPixelBitMask pixelInformation;
	uint32_t pixelsPerScanLine;
} GopModeInformation;

typedef struct {
	uint32_t maxModeIndex;
	uint32_t modeIndex;
	GopModeInformation *info;
	uint64_t sizeOfInfo;
	uintptr_t frameBufferBase;
	uint64_t frameBufferSize;
} GopMode;

typedef struct {
private:
	typedef Status(EFIAPI *_GopQueryMode)(void *instance, uint32_t modeIndex, uint64_t *sizeOfInfo, void *info);
	typedef Status(EFIAPI *_GopSetMode)(void *instance, uint32_t modeIndex);

	_GopQueryMode _queryMode;
	_GopSetMode _setMode;
	void *blt;	//  此函数指针暂不使用
public:
	GopMode *currentMode;

	Status queryMode(uint32_t modeIndex, uint64_t *sizeOfInfo, GopModeInformation **info) {
		return _queryMode(this, modeIndex, sizeOfInfo, info);
	}

	Status setMode(uint32_t modeIndex) {
		return _setMode(this, modeIndex);
	}
} GopHandle;

#define EFI_EDID_OVERRIDE_PROTOCOL_GUID                \
	{                                                    \
		0x48ecb431, 0xfb72, 0x45c0,                        \
		{ 0xa9, 0x22, 0xf4, 0x58, 0xfe, 0x04, 0x0b, 0xd5 } \
	}

#define EFI_EDID_DISCOVERED_PROTOCOL_GUID              \
	{                                                    \
		0x1c0c34f6, 0xd380, 0x41fa,                        \
		{ 0xa0, 0x49, 0x8a, 0xd0, 0x6c, 0x1a, 0x66, 0xaa } \
	}

#define EFI_EDID_ACTIVE_PROTOCOL_GUID                  \
	{                                                    \
		0xbd8c1056, 0x9f36, 0x44ec,                        \
		{ 0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86 } \
	}

typedef uint8_t *EdidInfo;

typedef struct {
private:
	typedef Status(EFIAPI *_GetEdid)(void *instance, Handle *childHandle, uint32_t *attributes, uint64_t *edidSize, uint8_t **edid);
	_GetEdid _getEdid;

public:
	Status getEdid(Handle *childHandle, uint32_t *attributes, uint64_t *edidSize, EdidInfo **edid) {
		return _getEdid(this, childHandle, attributes, edidSize, (uint8_t **)edid);
	}
} EdidOverrideHandle;

typedef struct {
	uint32_t sizeOfEdid;
	EdidInfo edid;
} EdidDiscoveredHandle;

typedef EdidDiscoveredHandle EdidActiveHandle;

#define EFI_MP_SERVICES_PROTOCOL_GUID                  \
	{                                                    \
		0x3fdda605, 0xa76e, 0x4f46,                        \
		{ 0xad, 0x29, 0x12, 0xf4, 0x53, 0x1b, 0x3d, 0x08 } \
	}

typedef struct {
private:
	typedef Status(EFIAPI *_StartupAllAps)(void *instance, Fn<void, void *> apMain, bool isSingleThread, Event::Event waitEvent, uint64_t timeout, void *apArgument, uint64_t **failedApList);
	void *_getNumberOfProcessors;
	void *_getProcessorInfo;
	_StartupAllAps _startupAllAPs;
	void *_startupThisAP;
	void *_switchBSP;
	void *_enableDisableAP;
	void *_whoAmI;

public:
	Status startupAllAps(Fn<void, void *> apMain) {
		return _startupAllAPs(this, apMain, false, (Event::Event)1, 0, nullptr, nullptr);
	}
} MpProtocol;

}	 // namespace LightEfi::Protocol