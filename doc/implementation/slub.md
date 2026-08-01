# SLUB 架构与演进约定

本文记录 Zero 内核对象分配器的当前结构、对齐策略和后续扩容方向。它描述已经存在的
实现边界，也约束 `TODO` 中“压力下使用更大连续 slab”的演进顺序。

## 一、职责分层

```text
buddy allocator
    提供按 order 分配的连续物理页
        ↓
SLUB cache
    管理固定 object_size、align、zone 和 ctor/dtor
        ↓
backing slab
    记录自己的 order、对象容量、首部 offset、freelist 和空闲计数
    并保留 buddy block head 的 allocation ownership
        ↓
kmalloc
    把通用尺寸请求路由到预建 cache
```

cache 只保存对所有 backing slab 都相同的策略；会随 slab order 或物理地址变化的数据
必须保存在 slab 首页的 `page_t::slub_priv` 中。当前每个 slab 独立记录：

- `order`：归还 buddy 时使用的真实 order。
- `objects`：该 slab 实际能容纳的对象数。
- `object_offset`：原始页基址到第一个对齐对象的距离。
- `freelist/freeobjs`：该 slab 的可分配对象和空闲计数。

这一分层允许同一 cache 未来安全地混用不同 order，而不会用 cache 级固定值错误回收
页面或验证对象边界。

buddy 用 `PG_BUDDY_ALLOCATED` 表示已分配 block head 的单次释放权。SLUB 初始化 backing
slab 时保留该标志，完全空闲时先清除 `PG_SLUB` 和 union 私有元数据，再由
`buddy_free_reclaimed_block()` 在 zone lock 内消费 ownership。这样 union 被 SLUB 覆盖不
会削弱 buddy 的 double-free 检查。

## 二、partial/full 状态机

每个 cache 使用两条链表：

```text
新 slab ──→ partial（freeobjs > 0）
                │ allocate 使 freeobjs == 0
                ▼
              full
                │ free 第一个对象
                ▼
             partial
                │ freeobjs == objects
                ▼
        归还 buddy（internal cache 除外）
```

分配只访问 `partial_slabs` 的首项，不扫描已经满的 slab。新 slab 和由 full 返回的 slab
都插入 partial 首部，使一段时间内的分配尽量集中在同一 backing slab。这样已经能取得
TODO 所期待的一部分局部性收益，同时避免为了局部性立即申请高 order block。

`full_slabs` 仍保留显式成员关系，用于从 full 状态释放第一个对象时可靠迁回 partial，
也便于后续统计压力和调试。

## 三、对齐策略

### 专用 SLUB cache

`slub_create_cache(object_size, align, ...)` 支持任意非零且不超过页大小的字节对齐，
包括 96、192 等非 2 次幂：

1. `actual_size` 向上取整为 align 的整数倍。
2. 每个 slab 使用 `% align` 计算首部 padding，而不是使用只适合 2 次幂的位掩码。
3. 对象容量根据该 slab 的真实 `object_offset` 和 order 计算。
4. free 路径相对同一个 object-area base 验证对象边界和步长。

该能力用于确实存在特殊 ABI 或硬件对齐需求的专用 cache，不代表通用分配应默认请求
“按对象尺寸对齐”。

### 通用 kmalloc cache

kmalloc 使用对象尺寸的最大 2 次幂因子作为自然对齐：

```text
align = size & -size

size 96   -> align 32, stride 96
size 192  -> align 64, stride 192
size 256  -> align 256, stride 256
```

这避免把 96-byte cache 扩成 128-byte stride，也避免为没有实际需求的 96-byte 地址
对齐引入页首 padding。4 KiB slab 中，96-byte cache 可容纳 42 个对象，只剩 64 字节；
如果强制使用 128-byte stride，则只能容纳 32 个对象。

Linux 6.14 的 kmalloc 也采用“尺寸的最大 2 次幂因子”策略；但 Linux slab 的通用 align
实现依赖位掩码型 `ALIGN()`，不能据此推导它支持 Zero 专用 cache 的任意整数对齐。

## 四、压力下扩大 slab order

`TODO` 中的想法有价值，但高 order slab 同时有收益和成本：

可能收益：

- 一次扩展提供更多相邻对象，减少频繁进入 buddy 的次数。
- 顺序分配对象可能获得更好的 TLB 和空间局部性。
- 在稳定的高占用 cache 中减少 slab metadata 和链表节点数量。

主要风险：

- 高 order block 更容易因 buddy 外部碎片而分配失败。
- 只释放部分对象时，整个大 slab 都不能归还，可能增加内部驻留内存。
- “对象物理连续”不自动等于缓存友好；实际收益取决于调用者访问模式。
- 固定阈值可能让短时 burst 永久改变 cache 行为。

因此当前只完成结构准备，不启用猜测式自动升 order。后续实现必须满足：

1. 以 cache 级统计量定义压力，例如连续扩展次数、live/capacity 比例和分配失败次数。
2. 限制最大增长幅度，例如不超过 `base_order + 2`。
3. 高 order 分配失败后逐级回退到 `base_order`，不得把可恢复 OOM 变成失败。
4. 压力消退后有衰减策略，不能只升不降。
5. 分别统计不同 order slab 的利用率、驻留页数和 buddy fallback。
6. 用可重复 workload 证明收益，再打开默认策略。

在这些条件满足前，partial/full 分离和“始终从 partial 首项分配”是默认的局部性策略。

## 五、验证要求

- kmalloc 96-byte cache 必须保持 `align=32`、`actual_size=96`。
- 一次分配超过单个 96-byte slab 容量，覆盖 partial → full、新 slab 创建路径。
- 从 full slab 释放对象后必须迁回 partial。
- slab 全空后 backing pages 必须回到 buddy，测试前后页计数一致。
- 专用非 2 次幂 align cache 需要独立定向测试后才能作为公共调用模式推广。
- 未来启用混合 order 时，必须增加高 order 失败回退和不同 order 同时回收测试。
