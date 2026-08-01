# 虚拟内存与内存对象

本文解释 Zero 中的页表操作、地址空间管理和用户态内存对象（memory object）。

## 页表结构

当前 Zero 只使用x86_64标准四级分页。固件已启用LA57五级分页时会在boot早期panic；运行时代码
不保留看似可用但未经验证的五级分支：

```text
虚拟地址（48-bit）
    │
    ├─ PGD index (bits 39-47) → Page Global Directory
    ├─ PUD index (bits 30-38) → Page Upper Directory
    ├─ PMD index (bits 21-29) → Page Middle Directory
    └─ PTE index (bits 12-20) → Page Table Entry → 物理页 (bits 0-11 = offset)
```

### 页面大小支持

- **4 KiB 页**：标准 PTE，最精细的映射粒度。
- **2 MiB 大页**：PMD 级别设置 `PAGE_PS`，跳过 PTE 层级。
- **1 GiB 大页**：PUD 级别设置 `PAGE_PS`，跳过 PMD/PTE 层级。

内核需要为 4 KiB 细粒度映射时（如 guard page、页保护修改），会自动拆分 2 MiB 或 1 GiB 大页为中继页表。

## 内核 vs 用户地址空间

```text
0x0000000000000000 ~ 0x00007FFFFFFFFFFF  用户态地址（48-bit canonical low half）
0xFFFF800000000000 ~ 0xFFFFFFFFFFFFFFFF  内核态地址（higher-half）
```

- 用户态代码只能访问低半地址。
- 内核使用 higher-half 映射访问所有物理内存（物理地址 + `g_machine_conf.vmem_higher_half_mask`）。
- 用户PGD实际是PML4 root。其`[256,511]`直接复制内核PML4高半，保证切换地址空间后内核仍可运行。
- 代码中的`p4d_t`/`paging_p4d_offset()`在当前四级模式是folded命名：没有真实PML5层，helper实际
  选择PML4 entry。它不表示LA57已部分支持。
- 所有公共 map/protect/unmap/translate 入口都验证 canonical virtual address；物理地址还
  必须落在 CPUID `MAXPHYADDR` 内，调用者错误不会被页表索引静默截断。

### MMIO cache type

early direct map 使用 2 MiB leaf 建立启动窗口。设备寄存器不能继续沿用可能为 WB 的普通
direct-map 属性：`paging_direct_map_set_uc()` 会在原 higher-half 地址上把完整 2 MiB leaf 或所需
4 KiB page 改成 UC、RW、NX，并完成 kernel TLB shootdown，因此不会再创建第二个缓存属性
冲突的 alias。这个接口只重标当前存在且保持 identity translation 的 direct-map leaf，不会创建
缺失页表路径，也不会恢复已由 `paging_direct_map_quarantine_mmio()` 移除的 alias。内核在进入
allocator/driver 初始化前把 IA32_PAT 固定为标准布局，因而
`PCD|PWT` 对应的 entry 3 明确是 UC，不依赖固件遗留 PAT。HPET、xAPIC、IOAPIC、PCI ECAM、AHCI 和 uACPI physical mapping 使用这条
路径；未完成的 framebuffer/Gen9 驱动只报告物理资源，不访问未建立 cache policy 的 BAR。

`paging_physical_range_in_direct_map_window()` 只做 overflow-safe 启动窗口 containment，不查询当前
PTE。调用者如果要依赖当前可访问性，必须使用会验证现存 translation 的操作接口，不能把窗口内误写成
当前仍 mapped。

## 核心页表操作

**文件**: `src/arch/x86_64/kernel/paging.c`

```c
pgd_t *paging_create_pgd(void);                            // 创建用户 PGD（高半复制内核）
int paging_map(pgd_t *pgd, vaddr, phys, flags);            // 映射（可覆盖旧映射）
int paging_map_noreplace(pgd_t *pgd, vaddr, phys, flags);  // 映射（已存在映射时失败）
int paging_protect(pgd_t *pgd, vaddr, flags);              // 修改权限
int paging_unmap(pgd_t *pgd, vaddr);                       // 取消映射
int paging_translate(pgd_t *pgd, vaddr, *out_paddr);       // 虚拟地址 → 物理地址
void paging_destroy_user_root(pgd_t *pgd);                 // 销毁整个用户 PGD
```

不能把当前复制PML4 `[256,511]`的做法原样用于LA57。五级分页下CR3 root是PML5，同一entry范围
代表57-bit高半。未来若支持LA57，需要独立的private user PML4和kernel PML4，通常分别挂到
`PML5[0]`与`PML5[511]`，并重新验证bootstrap、销毁和TLB协议。

### 映射时的大页拆分

`paging_map` 在需要时自动完成：

1. 遍历页表层级找到对应叶条目。
2. 如果遇到大页（`PAGE_PS`），调用 `split_2mb_page` / `split_1gb_page` 将大页拆分成 512 个 4 KiB 条目。
3. 在叶条目写入新映射。

### TLB shootdown

修改页表后必须通知其他 CPU 清除其 TLB 中的旧条目。流程：

```text
1. 用户低半持目标 `address_space_t::page_table_lock`；共享 kernel 高半持全局锁
2. 在锁内完成整批 PTE 修改或失败回滚
3. 本 CPU 执行 `invlpg`
4. 释放页表锁，恢复本地中断
5. 查找正在使用目标 PGD 的其他 CPU
6. 为每个目标 CPU 预留 mailbox
7. 发送定向 IPI
8. 目标 CPU 检查 active_pgd == 目标 PGD → invlpg
9. 等待所有目标 CPU 确认（generation-based）
10. 释放 mailbox
```

详见 `doc/learning/smp-and-tlb.md`。

## 内核栈分配

guarded stack 从 `GUARDED_STACK_ARENA_BASE` 的专用虚拟地址区间分配。
底层 allocator 只在 paging 实现内部接收 buddy order；调用者必须使用与用途绑定的
语义入口：

- `paging_thread_kernel_stack_alloc()`：固定 8 页，即 32 KiB usable。
- `paging_ist_stack_alloc()`：固定 4 页，即 16 KiB usable。

每个 arena slot 为 10 页，足以容纳最大的 thread kernel stack：

```text
thread kernel stack：
  ├─ 第 0 页：不可访问（guard page）
  ├─ 第 1~8 页：32 KiB usable（RW + NX）
  ├─ 第 9 页：不可访问（guard page）

IST stack：
  ├─ 第 0 页：不可访问（guard page）
  ├─ 第 1~4 页：16 KiB usable（RW + NX）
  ├─ 第 5 页：不可访问（guard page）
  └─ 第 6~9 页：未映射的 slot 余量
```

bitmap 管理 `GUARDED_STACK_ARENA_SLOTS` 个 slot。分配与释放都会验证紧邻
usable range 的两个 guard PTE 保持 non-present；若 guard 被其他 kernel mapping
路径占用，视为 arena 不变量损坏并 panic，而不是静默 unmap 其他映射。

## Memory Object

**文件**: `src/mm/memory/memory_object.c`, `include/mm/memory_object.h`

memory object 是用户态可操作的连续内存抽象。它把物理页的分配/释放、映射到地址空间、权限管理和 seal 封装在一起。

### 生命周期

```text
memory_object_create(size, &object)
    分配 metadata（pages 数组、page_seals 数组）
    当前 64-bit 构建受 kmalloc metadata 上限约束，最多 128 页（512 KiB）

memory_object_commit(object)
    锁内取得唯一 commit 权，锁外为全部 page 调用 buddy_alloc 并填写 0
    全部成功后重新加锁原子发布；失败时锁外回滚，不留下部分 commitment

memory_object_map_fixed(address_space, object, vaddr, protections)
    将 committed pages 映射到指定虚拟地址（noreplace）
    同一 object 可映射到多个 process；每个 address space 最多一个 mapping
    每个 mapping 持有独立 strong reference，并登记到目标 process 和 object
    从状态验证到最后一次 TLB flush 全程持有 address-space operation reference

memory_object_unmap_in(object, address_space)
    取消指定地址空间的映射。（物理页不被释放，可重新 map）
    普通 map/protect/unmap 入口都持有 operation reference；finalizer 使用不 flush 的
    QUIESCENT 专用入口，避免在已经停止运行的地址空间上重新取得 active reference

memory_object_destroy(object)
    发布 CLOSING 并释放 creator reference
    capability、mapping 或 operation 仍持有引用时，物理页和 metadata 延迟到最后引用释放
```

### 权限位（protections）

| 宏 | 含义 |
|----|------|
| `MEMORY_PROT_READ` | 可读 |
| `MEMORY_PROT_WRITE` | 可写 |
| `MEMORY_PROT_EXEC` | 可执行 |

**限制**：W+X 始终被拒绝。x86 对 present page 没有独立的“禁止读取”页表位，因此
当前接口要求所有映射都包含 `MEMORY_PROT_READ`；保护值为 0、WRITE-only 或
EXEC-only 均返回 `-EINVAL`。未来如果需要 `PROT_NONE`，必须使用 non-present 页表项
和独立的软件映射元数据表达，不能把 present user page 误当成不可读。

请求 `MEMORY_PROT_EXEC` 还要求 object 的每一页已经具有
`MEMORY_SEAL_EXEC_FINAL`；否则 map/protect 返回 `-EPERM`。因此代码发布顺序是先在可写、
不可执行 mapping 中完成内容，再撤销 writable mapping、施加 EXEC_FINAL seal，最后建立
RX mapping，不存在 RWX 中间态。

### Seal 机制

seal 是对每页的永久限制标志，只能增加不能撤销：

| 宏 | 含义 |
|----|------|
| `MEMORY_SEAL_NO_WRITE` | 该页不可写 |
| `MEMORY_SEAL_EXEC_FINAL` | 该页可执行，但自动附带 NO_WRITE |

seal 在 object commit 后即可设置。未映射或只读映射下可以继续增加 seal；已处在
writable mapping 下的 object 不能 seal（返回 `-EBUSY`）。

内核 direct-map 也执行同方向的门禁：物理 direct-map 默认 NX，内核 text 页在内存分配器
接管前被拆分并验证为 RX；AP bootstrap 页只在启动期间可执行，并在 AP 启动完成后恢复为
RX。该约束避免通过 writable direct-map alias 修改正在执行的内核代码。

### 对象存活与远程 mapping

memory object 只使用 kobject strong reference 管理存活：creator、capability entry、
mapping record 和正在执行的 operation 各自持有明确引用。map/install 成功后
creator 释放初始引用；process finalizer 只拆 mapping 并关闭 capability table，不再
维护 memory-object 专用 owner 链。

`MEMORY_MAP_PROCESS` 的 V1 语义是在同时验证 memory `MAP` right 和目标
process `MAP_MEMORY` right 后，向目标 address space 提交一个持久 mapping。该 mapping
由目标 address space 拥有，不是 source capability derivation tree 的 child；因此 close/revoke
source capability 不会追溯撤销已提交 mapping。构造失败时 loader 通过 terminate inert
process 全量回滚。未来若需独立撤销单个远程 mapping，必须引入 mapping kobject/handle
及其 revoke/drain 协议。当前 checkpoint 内不能静默改变该效果语义；长期 ABI 兼容义务仍以
`../abi/lifecycle.md` 的显式 promotion 为准。

## 当前阶段的明确限制

1. `address_space_t` 已封装 PGD 和用户低半页表锁，但 PGD 尚未完全 opaque。
2. unmap 会在页表锁内摘除空的中继表，完成 TLB shootdown 后再归还页表物理页。
3. `ipcbuf` 仍是 Phase 3 内核原型；其映射现会持有 address-space active
   reference，process reaper 在进入 QUIESCENT 前统一撤销，但尚未替换为
   capability-backed 用户 ABI。它使用全局裸 handle，固定建立 RW+NX mapping，因而不存在
   executable mapping 绕过，但也没有 memory-object authority、seal、owner 或 quota；不得直接
   开放给 ring 3。
4. memory object metadata 当前使用最大 1024-byte 的 `kmalloc` object；64-bit 构建最多
   128 个 page pointer，即 logical size 最多 512 KiB，超限返回 `-E2BIG`。

## 继续阅读

- 头文件：`include/mm/memory_object.h`
- 实现：`src/mm/memory/memory_object.c`
- 页表操作：`src/arch/x86_64/kernel/paging.c`
- 物理内存：`doc/learning/memory-layers.md`
