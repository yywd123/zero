#pragma once

#ifndef LIGHTEFI_DECLAREA
#error 请勿单独include这个头文件 请使用efi.hpp代替
#endif

namespace LightEfi {

typedef struct DevicePath {
	enum class NodeType : uint8_t {
		Undefined,
		Hardware,
		ACPI,
		Messaging,
		Media,
		BIOS,
		End = 0x7f
	} type;

	uint8_t subType;
	uint16_t length;

	template<typename T>
	T *convertType()
		requires(std::is_base_of<DevicePath, T>::value)
	{
		return (T *)this;
	}
} DevicePath;

}	 // namespace LightEfi