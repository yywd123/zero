/*
 * SLUB allocator 公共契约。
 *
 * 一个 cache 管理一种固定逻辑大小的对象。object_size 是调用者请求大小，
 * actual_size 是加入 intrusive freelist 节点并满足 align 后的实际步长。
 * align 是字节对齐要求：必须非零且不超过页大小，但不要求是 2 的幂。
 * 实现通过取模计算首部 padding，不能用只适用于 2 次幂的位掩码 ALIGN。
 * partial_slabs 只保存仍有空闲对象的 slab，full_slabs 保存已满 slab；分配始终从
 * partial 首项取得对象，不扫描 full slab。order、对象数和首部 offset 属于每个
 * backing slab，为未来按压力选择不同 order 留出结构边界。
 * 完全空闲的普通 slab 会归还 buddy，保存 slub_cache_t 自身的 internal cache 除外。
 *
 * ctor 在对象取出且 cache lock 已释放后调用；dtor 也在 cache lock 外调用。对象在
 * dtor 返回前尚未发布到 freelist，因此 backing slab 仍由该对象固定、不会被回收。
 * backing slab 扩展失败时，分配接口通过 NULL 向调用者传播 OOM。
 *
 * 详见 doc/learning/memory-layers.md
 */
#pragma once

#include <utils/list.h>
#include <utils/lock.h>
#include <mm/buddy.h>

#define SLUB_DMA   BIT(0)
#define SLUB_DMA32 BIT(1)

typedef list_node_t slub_object_t;

typedef struct slub_cache_t {
	irq_spinlock_t lock;

	uint16_t align;

	uint16_t object_size;
	uint16_t actual_size;

	uint8_t base_order;
	list_node_t partial_slabs;
	list_node_t full_slabs;

	uint8_t zone;

	void (*ctor)(struct slub_cache_t *, void *);
	void (*dtor)(struct slub_cache_t *, void *);
} slub_cache_t;

#define SLUB_SMALL_OBJECT_MAXSIZE (512)
#define SLUB_SMALL_OBJECT_AREA_SIZE (0x1000)
#define SLUB_LARGE_OBJECTS_PER_AREA (8)
#define SLUB_MIN_OBJECT_SIZE (sizeof(slub_object_t))
#define SLUB_MAX_OBJECT_SIZE (32768)

void slub_init(void);

/* 从 cache 分配一个对象；backing slab OOM 时返回 NULL。 */
void *slub_allocate(slub_cache_t *cache);
/* obj 必须来自 SLUB；double free 或错误指针属于内核不变量错误。 */
void  slub_free(void *obj);
/*
 * 创建 cache；align 支持 96/192 等非 2 次幂值。
 * 参数无效或 internal cache OOM 时返回 NULL。
 */
slub_cache_t *slub_create_cache(uint16_t object_size, uint16_t align, uint8_t buddy_zone,
								void (*ctor)(slub_cache_t *, void *),
								void (*dtor)(slub_cache_t *, void *));


void slub_dump_cache(slub_cache_t *cache);

#ifdef QEMU_INTEGRATION_TEST
/* 仅供 guest 集成测试验证 backing slab OOM 传播与失败回滚。 */
void slub_test_fail_next_extend(slub_cache_t *cache);
#endif
