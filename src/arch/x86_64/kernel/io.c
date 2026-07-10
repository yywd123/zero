#include <kernel/io.h>

void io_write8(uint16_t port, uint8_t val) {
	__asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

void io_write16(uint16_t port, uint16_t val) {
	__asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

void io_write32(uint16_t port, uint32_t val) {
	__asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

uint8_t io_read8(uint16_t port) {
	uint8_t val;
	__asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
	return val;
}

uint16_t io_read16(uint16_t port) {
	uint16_t val;
	__asm__ volatile("inw %1, %0" : "=a"(val) : "Nd"(port));
	return val;
}

uint32_t io_read32(uint16_t port) {
	uint32_t val;
	__asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(port));
	return val;
}

void io_wrmsr(uint32_t msr, uint64_t val) {
	__asm__ volatile("wrmsr"
									 :
									 : "a"(val & 0xFFFFFFFF), "d"(val >> 32), "c"(msr)
									 : "memory");
}

uint64_t io_rdmsr(uint32_t msr) {
	uint32_t low, high;
	__asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr) : "memory");
	return (uint64_t)high << 32 | low;
}