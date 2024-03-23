#pragma once

namespace zero::Arch {

typedef struct {
private:
	uint16_t limit0;
	uint16_t base0;
	uint8_t base1;
	unsigned flag : 4;
	unsigned descType : 1;
	unsigned privilege : 2;
	bool isVaild : 1;
	unsigned limit1 : 4;
	unsigned usused : 4;
	uint8_t base2;
	uint32_t base3;
	uint32_t reserved;

public:
	void
	set(void *base, uint32_t limit, uint8_t _flag) {
		this->isVaild = true;
		this->descType = 0;
		this->privilege = 0;
		this->flag = _flag;
		this->limit0 = (limit & 0xffff);
		this->limit1 = (limit >> 16) & 0b1111;
		this->base0 = ((uintptr_t)base & 0xffff);
		this->base1 = ((uintptr_t)base >> 16) & 0xff;
		this->base2 = ((uintptr_t)base >> 24) & 0xff;
		this->base3 = ((uintptr_t)base >> 32);
	}

	void clear() {
		*(__uint128_t *)this = 0;
	}
} __packed SystemGlobalDescriptor;

typedef struct {
private:
	uint32_t unused0;
	uint8_t unused1;
	unsigned flag : 4;
	unsigned descType : 1;
	unsigned privilege : 2;
	bool isVaild : 1;
	unsigned unused2 : 4;
	unsigned reserved : 1;
	bool isLongModeCode : 1;
	unsigned unused3 : 2;
	uint8_t unused4;

public:
	void set(unsigned _privilege, unsigned _flag) {
		clear();
		this->isVaild = true;
		this->isLongModeCode = checkFlag(_flag, BIT(3));
		this->descType = 1;
		this->privilege = _privilege;
		this->flag = _flag;
	}

	SystemGlobalDescriptor *systemDescriptor() {
		return (SystemGlobalDescriptor *)this;
	}

	void clear() {
		*(uint64_t *)this = 0;
	}
} __packed GlobalDescriptor;

typedef struct {
private:
	uint16_t offset0;
	uint16_t selector;
	uint8_t ist;
	uint8_t attributes;
	uint16_t offset1;
	uint32_t offset2;
	uint32_t reserved;

public:
	void set(uintptr_t entryPoint, uint16_t _selector, uint8_t _ist, uint8_t type) {
		this->offset0 = (entryPoint & 0xffff);
		this->selector = _selector;
		this->ist = (_ist & 7);
		this->attributes = type;
		this->offset1 = ((entryPoint >> 16) & 0xffff);
		this->offset2 = ((entryPoint >> 32) & 0xffffffff);
		this->reserved = 0;
	}
} __packed InterruptDescriptor;

typedef struct {
	uint32_t reserved0;
	uintptr_t rsp[3];
	uint64_t reserved1;
	uintptr_t ist[7];
	uint64_t reserved2;
	uint16_t reserved3;
	uint16_t iopb;

	enum {
		Available = 0x9,
		Busy = 0xb
	};
} __packed TaskStateSegment;

template<typename T>
struct _DescriptorTable {
	uint16_t size;
	T *descriptor;

	_DescriptorTable(T *desc, uint16_t descCount) :
		size(sizeof(T) * descCount - 1), descriptor(desc) {
	}
} __packed;

template<typename T>
using DescriptorTable = struct _DescriptorTable<T>;

}	 // namespace zero::Arch