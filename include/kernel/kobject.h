/*
 * Capability 可引用对象的公共生命周期。
 *
 * strong_refs 只保证对象内存仍然存在；具体操作仍要检查 lifecycle
 * 和对象自己的状态。最后一个引用归零后，内核在 reaper 安全点调用 release；
 * hosted 单测实现则同步调用 release。
 *
 * 引用规则：
 *   kobject_init() 创建初始 strong reference。
 *   kobject_try_get() 成功后，调用者必须最终调用 kobject_put()。
 *   capability entry 和正在执行的 operation 分别持有独立引用。
 *   release 回调只在最后一个引用释放时执行，且不得再次访问已释放对象。
 */
#pragma once

#include <zero/abi.h>

typedef enum {
	KOBJECT_TYPE_MEMORY_OBJECT = ZERO_ABI_OBJECT_MEMORY_OBJECT,
	KOBJECT_TYPE_PROCESS = ZERO_ABI_OBJECT_PROCESS,
	KOBJECT_TYPE_THREAD = ZERO_ABI_OBJECT_THREAD,
	KOBJECT_TYPE_MEMORY_SLICE = ZERO_ABI_OBJECT_MEMORY_SLICE,
	KOBJECT_TYPE_ENDPOINT = ZERO_ABI_OBJECT_ENDPOINT,
	KOBJECT_TYPE_WAIT_TOKEN = ZERO_ABI_OBJECT_WAIT_TOKEN,
	KOBJECT_TYPE_RESOURCE_DOMAIN = ZERO_ABI_OBJECT_RESOURCE_DOMAIN,
	KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG = ZERO_ABI_OBJECT_DEVICE_DISCOVERY_CATALOG,
	KOBJECT_TYPE_DEVICE_DISCOVERY_SCAN = ZERO_ABI_OBJECT_DEVICE_DISCOVERY_SCAN,
	KOBJECT_TYPE_DEVICE_DISCOVERY_VIEW = ZERO_ABI_OBJECT_DEVICE_DISCOVERY_VIEW,
	KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL = ZERO_ABI_OBJECT_DEVICE_CLAIM_PROPOSAL,
	KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT = ZERO_ABI_OBJECT_DEVICE_CLAIM_RECEIPT,
	KOBJECT_TYPE_DEVICE_CLAIM_CONTROL = ZERO_ABI_OBJECT_DEVICE_CLAIM_CONTROL,
	KOBJECT_TYPE_DEVICE_RESOURCE_BUNDLE = ZERO_ABI_OBJECT_DEVICE_RESOURCE_BUNDLE,
	KOBJECT_TYPE_DEVICE_PIO_RESOURCE = ZERO_ABI_OBJECT_DEVICE_PIO_RESOURCE,
	KOBJECT_TYPE_DEVICE_CLAIM_MMIO_RESOURCE = ZERO_ABI_OBJECT_DEVICE_CLAIM_MMIO_RESOURCE,
	KOBJECT_TYPE_DEVICE_CLAIM_MMIO_MAPPING = ZERO_ABI_OBJECT_DEVICE_CLAIM_MMIO_MAPPING,
	KOBJECT_TYPE_DEVICE_CLAIM_IRQ_RESOURCE = ZERO_ABI_OBJECT_DEVICE_CLAIM_IRQ_RESOURCE,
	KOBJECT_TYPE_DEVICE_CLAIM_PIO_RESOURCE = ZERO_ABI_OBJECT_DEVICE_CLAIM_PIO_RESOURCE,
	KOBJECT_TYPE_WAITSET = ZERO_ABI_OBJECT_WAITSET,
	KOBJECT_TYPE_CALL_COMPLETION = ZERO_ABI_OBJECT_CALL_COMPLETION,
	KOBJECT_TYPE_FIRMWARE_WINDOW = ZERO_ABI_OBJECT_FIRMWARE_WINDOW,
	KOBJECT_TYPE_PCI_WINDOW = ZERO_ABI_OBJECT_PCI_WINDOW,
	KOBJECT_TYPE_RESOURCE_GRANT = ZERO_ABI_OBJECT_RESOURCE_GRANT,
	/* Internal-only types are never valid capability lookup descriptors. */
	KOBJECT_TYPE_INTERNAL_PROCESS_CONSTRUCTION = 32,
	KOBJECT_TYPE_INTERNAL_FIRMWARE_WINDOW = 33,
	KOBJECT_TYPE_INTERNAL_FIRMWARE_WINDOW_MAPPING = 34,
	KOBJECT_TYPE_INTERNAL_PCI_WINDOW_MAPPING = 35,
} kobject_type_t;

#define KOBJECT_TYPE_FIRST KOBJECT_TYPE_MEMORY_OBJECT
#define KOBJECT_TYPE_LAST KOBJECT_TYPE_RESOURCE_GRANT
#define KOBJECT_TYPE_REAPER_LAST KOBJECT_TYPE_INTERNAL_PCI_WINDOW_MAPPING

typedef enum {
	KOBJECT_LIVE,
	KOBJECT_CLOSING,
	KOBJECT_DEAD,
} kobject_lifecycle_t;

typedef struct kobject kobject_t;

typedef void (*kobject_release_t)(kobject_t *object);

struct kobject {
	kobject_type_t type;
	volatile uint32_t strong_refs;
	volatile uint32_t lifecycle;
	uint64_t debug_id;
	kobject_release_t release;
	struct kobject *retire_next;
	bool retire_queued;
};

void kobject_init(kobject_t *object, kobject_type_t type,
	kobject_release_t release);
/* 仅在引用计数尚未归零时取得 strong reference。 */
bool kobject_try_get(kobject_t *object);
/*
 * 取得只允许在 LIVE 阶段开始的 operation reference。
 * 成功返回后，操作与并发 closing 的线性化顺序已经确定；失败不持有引用。
 */
bool kobject_try_get_live(kobject_t *object);
/*
 * 原子发布 LIVE -> CLOSING。成功返回 0；已经 closing/dead 返回 -EOBJCLOSED。
 * 发布后，新 kobject_try_get_live() 不得成功，已有引用仍可安全完成。
 */
int kobject_begin_close(kobject_t *object);
/* 释放一个 strong reference；内核的最后一个引用进入 retire queue。 */
void kobject_put(kobject_t *object);
/* 在无 ranked lock 的 scheduler/idle 安全点执行有界物理析构。 */
void kobject_reap(size_t budget);

#ifdef ZERO_HOST_TEST
typedef bool (*kobject_test_retire_t)(kobject_t *object);
void kobject_set_test_retire(kobject_test_retire_t retire);
#endif
