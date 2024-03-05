#pragma once

namespace zero::Memory::KAlloc {

void initialize();

extern "C" void *malloc(size_t size);
extern "C" void free(void *p);

}	 // namespace zero::Memory::KAlloc