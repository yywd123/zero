#pragma once

#ifndef LIGHTEFI_DECLAREA
#error 请勿单独include这个头文件 请使用efi.hpp代替
#endif

namespace LightEfi::Builtins {

void *
__builtin_memmove(void *dest, const void *src, size_t n);

void *
__builtin_memcpy(void *dest, const void *src, size_t n);

int
__builtin_memcmp(const void *buf1, const void *buf2, unsigned long size);

void *
__builtin_memset(void *p, int data, size_t size);

}	 // namespace LightEfi::Builtins