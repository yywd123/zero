#pragma once

#define mfence ASM("mfence")

namespace zero::AsmHelper {

extern "C" void hlt();
extern "C" void cli();
extern "C" void sti();

extern "C" void outb(uint16_t port, uint8_t value);
extern "C" void outw(uint16_t port, uint16_t value);
extern "C" void outl(uint16_t port, uint32_t value);
extern "C" uint8_t inb(uint16_t port);
extern "C" uint16_t inw(uint16_t port);
extern "C" uint32_t inl(uint16_t port);

extern "C" uint64_t rdmsr(uint64_t id);
extern "C" void wrmsr(uint64_t id, uint64_t val);

extern "C" uint64_t rflags();

extern "C" void invlpg(uintptr_t vaddr);

}	 // namespace zero::AsmHelper