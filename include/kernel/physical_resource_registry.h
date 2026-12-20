#pragma once

#include <stdint.h>

#define PHYSICAL_RESOURCE_PROTECTED_CAPACITY 256U

#define PHYSICAL_RESOURCE_PROTECTED_RAM (UINT32_C(1) << 0)
#define PHYSICAL_RESOURCE_PROTECTED_BUDDY (UINT32_C(1) << 1)
#define PHYSICAL_RESOURCE_PROTECTED_KERNEL (UINT32_C(1) << 2)
#define PHYSICAL_RESOURCE_PROTECTED_FIRMWARE (UINT32_C(1) << 3)
#define PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS (UINT32_C(1) << 4)
#define PHYSICAL_RESOURCE_PROTECTED_MASK (PHYSICAL_RESOURCE_PROTECTED_RAM \
	| PHYSICAL_RESOURCE_PROTECTED_BUDDY \
	| PHYSICAL_RESOURCE_PROTECTED_KERNEL \
	| PHYSICAL_RESOURCE_PROTECTED_FIRMWARE \
	| PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS)

/* Trusted-kernel publication API. It is fixed-capacity and performs no allocation. */
int physical_resource_registry_protect(uint64_t base, uint64_t length,
	uint32_t kinds);
/*
 * 只读查询：range 与任一 protected interval（且 kinds 相交）重叠时返回 -EPERM。
 * 给资源仲裁用——protected 区间是 Kernel/Firmware 独占的，任何"再派发一次"都必须先问过它。
 */
int physical_resource_registry_check_protected(uint64_t base, uint64_t length,
	uint32_t kinds);

#ifdef ZERO_HOST_TEST
void physical_resource_registry_test_reset(void);
#endif
