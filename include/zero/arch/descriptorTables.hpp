#pragma once

namespace zero::Arch::DescriptorTables {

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
	enum class DescriptorFlag : uint8_t {
		TSS_AVALIABLE = 0x9,
		TSS_BUSY = 0xb
	};

	void
	set(void *base, uint32_t limit, DescriptorFlag _flag) {
		this->isVaild = true;
		this->descType = 0;
		this->privilege = 0;
		this->flag = (uint8_t)_flag;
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
		this->isVaild = true;
		this->isLongModeCode = checkFlag(_flag, BIT(3));
		this->descType = 1;
		this->privilege = _privilege;
		this->flag = _flag;
	}

	SystemGlobalDescriptor *toSystemGlobalDescriptor() {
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
} __packed TaskStateSegment;

template<typename T>
struct _DescriptorTable {
	uint16_t size;
	Ptr<T> descriptor;

	_DescriptorTable(Ptr<T> desc, uint16_t descCount) :
		size(sizeof(T) * descCount - 1), descriptor(desc) {
	}
} __packed;

template<typename T>
using DescriptorTable = struct _DescriptorTable<T>;

/**
 * @brief 加载给定的gdt和idt
 *
 * @param gdt gdt列表项数组
 * @param gdtEntryCount gdt列表项数组的元素数量
 * @param idt idt列表项数组
 *
 * @attention 关于gdt和idt的格式 有以下注意
 * idt:	项目数量必须为256个
 * gdt:	1. 第一个项必须置0	([0])
 * 			2. 第二个是ring0的代码段 ([1])
 * 			3. 从第三到第五个项目依次排列ring1-3的代码段	([2-4])
 * 			4. 第六个项用于tss	([5-6], 该项占两个普通项的位置)
 */
void load(GlobalDescriptor *gdt, uint16_t gdtEntryCount, InterruptDescriptor idt[256]);

}	 // namespace zero::Arch::DescriptorTables