# 架构头文件与 #include_next

本文解释 Zero 如何用 `#include_next` 将通用定义和架构相关定义分两层组织，以及普通调用者为什么不需要关心当前 CPU 架构。

## 问题

x86_64 架构有特定类型（如 `pgd_t`、`pte_t`、`pud_t`）和底层操作（如 `paging_invlpg`、`paging_is_la57`），这些类型和操作在通用内核代码中也会用到。但是：

- 通用调用者（如调度器、内存管理器）依赖的是 paging 功能，而不是"x86_64 分页"。
- 如果每个调用者都写 `#include <arch/x86_64/kernel/paging.h>`，未来移植到其他架构时需要修改所有包含点。

## 解决方案

Zero 使用 GCC 扩展 `#include_next` 实现 facade header：

```text
#include <kernel/paging.h>
    |
    v
include/kernel/paging.h             （通用入口）
    - 声明通用结构或为空
    - 最后包含 #include_next <kernel/paging.h>
    |
    v
include/arch/x86_64/kernel/paging.h （架构补充）
    - 定义 x86_64 专属类型（pgd_t / pte_t / ...）
    - 定义页表常量（PAGE_P / PAGE_RW / ...）
    - 声明架构底层操作（paging_invlpg / paging_is_la57）
```

搜索路径 `-Iinclude/arch/x86_64` 被放在 `-Iinclude` 之后，所以 `#include_next` 会跳过 `include/kernel/paging.h` 自身，从 `include/arch/x86_64/kernel/paging.h` 继续。

## 示例

### 调用者

```c
// src/mm/memory_object.c
#include <kernel/paging.h>   // 只需这一行
```

### 通用 facade header

```c
// include/kernel/paging.h
#pragma once
// 此处可放通用定义（通常很少）
#include_next <kernel/paging.h>  // 引入架构定义
```

### 架构 header

```c
// include/arch/x86_64/kernel/paging.h
#pragma once
// 所有 x86_64 页表类型、常量和操作
typedef uint64_t pgd_t;
typedef uint64_t pte_t;
// ...
```

## 哪些头文件用了这个机制

当前使用了 `#include_next` 的 facade header：

- `include/kernel/paging.h` → `include/arch/x86_64/kernel/paging.h`
- `include/kernel/intr.h` → `include/arch/x86_64/kernel/intr.h`
- `include/mm/pmem.h` → `include/arch/x86_64/mm/pmem.h`

## 为什么要这样做而不是直接写 `#include <arch/x86_64/...>` ？

因为调用者关心的是"我需要 paging 功能"，而不是"我需要 x86_64 paging"。facade header 在编译期隐式选择了当前架构的对应头文件，使得：

1. 通用代码不包含架构相关路径。
2. 换架构时只需要改编译参数中的 `-Iinclude/arch/$(ARCH)`。
3. 通用 header 中可以放架构无关的公共定义。
