# 物理内存管理层次

本文用简单层次说明 Zero 如何从 UEFI 内存映射到最终的 `kmalloc()` 调用。

## 整体层次

```text
UEFI memory map（固件提供的物理内存描述）
    │
    v
pmem（物理页元数据）
    为每个可用物理页建立 page_t 记录
    │
    v
buddy allocator（伙伴分配器）
    以 2^order 个连续物理页为单位分配
    │
    v
SLUB allocator
    把 buddy 分配的物理页切成多个相同大小的小对象
    │
    v
kmalloc（内核堆分配入口）
    根据请求大小选择合适的 SLUB cache
```

## 第一层：pmem（物理内存元数据）

**文件**: `src/mm/pmem.c`, `include/mm/pmem.h`

### 初始化过程

1. 先取得 UEFI memory map 所需尺寸，并验证 descriptor 大小和总容量上限。
2. 使用 `EfiLoaderData` pool 保存 memory map；map 增长时有界扩容并重新获取。
3. 使用最新 map key 调用 `ExitBootServices()`；key 失效时有界重试。
4. 排序并验证 descriptor 的页对齐、`MAXPHYADDR`、区间算术和互不重叠。
5. 调用 `SetVirtualAddressMap()` 将运行时服务映射到 higher half。
6. 为每个 4 KiB 物理页分配一个 `page_t` 元数据记录（在 `pmem_init_mmap` 中），再将
   可用区域注册到 buddy allocator。

### page_t 结构体

每个物理页有一个 `page_t`，包含：

- `flags`：`PG_USED` | `PG_SLUB` | `PG_BUDDY` | `PG_PAGETABLE` |
  `PG_BUDDY_ALLOCATED`，记录当前用途和 buddy block ownership。
- 根据 flags，`slub_priv` 或 `buddy_priv` union 之一有效。

**同一时刻只有一种用途有效**：
- `PG_BUDDY` → `buddy_priv`（order、zone、freelist node）
- `PG_SLUB` → `slub_priv`（cache、slub_page、freelist、free count）

`PG_BUDDY_ALLOCATED` 是正交的 ownership 标志：只出现在已分配 block 的 head，SLUB 等
上层即使复用 union，也必须把它保留到 `buddy_free` 的线性化点。free 在 zone lock 内消费
该标志，因此已经合并成内部页的旧 head 不能再次释放。

`memory_object` 的数据页（包括高阶 block 的 tail page）另设 `PG_MEMORY_OBJECT`；
`user_output_transaction` 接受该标志，因为 tail page 不能靠 block-head-only 的
`PG_BUDDY_ALLOCATED` 证明自己是普通 RAM。extent 释放前必须逐页清除
`PG_MEMORY_OBJECT`，否则 buddy 复用后会把旧页误认成对象页。

## 第二层：buddy allocator

**文件**: `src/mm/buddy.c`, `include/mm/buddy.h`

### 分配单位

以 2^order 个**连续**的 4 KiB 物理页为单位。order 范围 0（1 页 = 4 KiB）到 10（1024 页 = 4 MiB）。

### 三个 memory zone

| Zone | 物理地址范围 | 用途 |
|------|-------------|------|
| `ZONE_DMA` | 0 ~ 16 MiB | ISA DMA 设备 |
| `ZONE_DMA32` | 16 MiB ~ 4 GiB | 32-bit 总线 DMA 设备 |
| `ZONE_NORMAL` | 4 GiB 以上 | 普通分配 |

分配时从指定 zone 向下 fallback：`ZONE_DMA32` 满时尝试 `ZONE_DMA`。

### 分配 API

初始化入口`buddy_add_region(physical_start, n4kpages)`使用物理地址；buddy按PFN完成
zone划分、分裂和合并，不接受higher-half direct-map alias。只有访问对应的`page_t`
metadata时，PMEM层才使用内核可访问的虚拟alias。

```c
page_t *buddy_alloc(uint8_t zone, uint8_t order);
```

`buddy_alloc` 失败时返回 `NULL`。初始化阶段无法缺少的资源可以由调用者明确
`panic`；能够重试或向上传播失败的路径应返回错误。

```c
void buddy_free(page_t *page);
```

释放时会自动向上合并连续的 buddy block 以减少碎片。重复释放、非 block head 或损坏的
ownership metadata 属于内核不变量错误。

### 分裂与合并

- **分裂**：请求 order N 但只有 order N+1 的 block 可用时，把大 block 一分为二，一半分配一半放回 freelist。
- **合并**：释放时如果相邻 buddy 也空闲且 order 相同，合并为 order+1 的大 block。

## 第三层：SLUB allocator

**文件**: `src/mm/slub.c`, `include/mm/slub.h`

### 设计

SLUB 不直接管理物理内存，而是在 buddy 分配的物理页（称为 slub page）上切割出固定大小的对象。

### cache

每个 SLUB cache 对应一种对象大小（如 16、32、64 … 1024 字节）。

```c
slub_cache_t *slub_create_cache(object_size, align, buddy_zone, ctor, dtor);
void *slub_allocate(slub_cache_t *cache);
void slub_free(void *obj);
```

当 buddy 无法提供新的 slub page 时，`slub_allocate` 返回 `NULL`。只有
`kmalloc_init` 创建基础 cache 失败这种无法继续启动的路径会明确 `panic`。
`align` 必须非零且不超过页大小，但不要求是 2 的幂。SLUB 会把每个 slab 的首对象
地址向上对齐，并按最坏情况预留首部 padding；对象步长是 align 的整数倍，因此
96、192 等非 2 次幂对齐也能由实现保证。

这点是 Zero 自己明确提供的契约，**不能表述为与 Linux SLUB 相同**。Linux 6.14 的
`calculate_alignment()` 只把请求提升到架构最小对齐并按指针大小取整，随后
`find_mergeable()` 和 `do_kmem_cache_create()` 会把该值传给位掩码实现的 `ALIGN()`；
这条实现路径隐含要求 alignment 是 2 的幂。Linux 的 kmalloc cache 也明确只保证
“对象尺寸的最大 2 次幂因子”对齐，例如 96-byte 对象通常保证 32-byte 对齐，而不是
96-byte 对齐。Zero 没有复用位掩码 `ALIGN()`：它用 `% align` 计算每个 slab 的首部
padding，所以能够兑现任意正整数对齐。

cache 把 backing slab 分为 `partial_slabs` 和 `full_slabs`。分配只访问 partial 首项；
slab 被取空时移入 full，从 full 释放第一个对象时迁回 partial，完全空闲后归还 buddy。
每个 slab 自己保存 order、对象容量和首部 offset，因此这些值不会被错误地假定为
cache 全局常量。完整状态机和演进约定见 `doc/implementation/slub.md`。

### 两种分配模式

- **小对象**（≤ SLUB_SMALL_OBJECT_MAXSIZE）：从 order-0（单页 4 KiB）slub page 分配。
- **大对象**：从更高 order 的 slub page 分配，每页能容纳的对象数更少。

### 回收 slub page

当 slub page 中所有对象都被释放（`freeobjs == objects_per_slub`），将整页归还给 buddy allocator。

注意：SLUB 内部 cache（存储 `slub_cache_t` metadata 本身的 cache）永不回收。

## 第四层：kmalloc

**文件**: `src/mm/kmalloc.c`, `include/mm/kmalloc.h`

kmalloc cache 使用对象尺寸的最大 2 次幂因子作为自然对齐，即 `size & -size`。
96-byte cache 使用 32-byte 对齐和 96-byte stride，192-byte cache 使用 64-byte
对齐和 192-byte stride；256/512/1024-byte cache 仍分别保持同尺寸对齐，因此可供
有更强硬件对齐要求的 DMA 结构使用。任意整数对齐能力保留给显式创建的专用 cache。

### 入口

```c
void *kmalloc(size_t size, uint8_t flags);
void kfree(void *p);
```

### 选择逻辑

1. 根据 `flags` 选择 zone：`SLUB_DMA` → `ZONE_DMA`，`SLUB_DMA32` → `ZONE_DMA32`，0 →
   `ZONE_NORMAL`。两个 DMA 位互斥；冲突组合或未知位返回 `NULL`。
2. 根据 `size` 选择最接近的 cache（预定义大小见 `src/mm/kmalloc.c` 的 `kmalloc_sizes[]`，共 10 档：16、32、64、96、128、192、256、512、1024、2048；超过 2048 或 OOM 返回 `NULL`）。
3. 调用 `slub_allocate(cache)`。

## 常见问题

**Q: kmalloc 的内存在哪里？**

kmalloc 最终从 buddy 分配的物理页中获取。物理页被映射到 higher-half 虚拟地址，kernel 代码可直接用 virtual address 访问。

**Q: slub_priv 和 buddy_priv 是否同时有效？**

不。一个物理页同一时刻只有一种 union 用途。`PG_BUDDY` 时看 `buddy_priv`，`PG_SLUB` 时看
`slub_priv`；`PG_BUDDY_ALLOCATED` 只表示上层仍持有整个 buddy block，不改变 union 的解释。

**Q: 为什么需要四层？**

- UEFI MMAP 是一次性的物理内存发现。
- buddy 解决"分配连续多页"问题。
- SLUB 解决"频繁分配/释放小对象的性能"问题。
- kmalloc 是面向调用者的统一入口，隐藏了 cache 选择和 zone 细节。

## 继续阅读

- 头文件：`include/mm/pmem.h`、`include/mm/buddy.h`、`include/mm/slub.h`、`include/mm/kmalloc.h`
- 实现：`src/mm/pmem.c`、`src/mm/buddy.c`、`src/mm/slub.c`、`src/mm/kmalloc.c`
- 虚拟内存：`doc/learning/virtual-memory.md`
