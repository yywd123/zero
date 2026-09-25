#pragma once

#include <stdint.h>

/*
 * Capability 操作的核心系统调用编号。
 *
 * 这些编号原先分配在 `include/zero/abi.h` 的低端段。低端段位于实验命名空间
 * 建立之前，当时把"已实现并进入公开头文件"当成了保留依据；但编号不复用的
 * 正当性只来自真实引用渠道——已发布二进制、持久数据和第三方消费者，Zero
 * 目前三者皆无，所以低端不构成保留位。编号随本区域迁入实验编号段，低端不再
 * 分配给任何系统调用，未分配编号按 unknown syscall 返回 `-ENOSYS`。
 *
 * 编号编码、area 登记和复用规则见 `doc/roadmap/entry-abi.md`；本区域独占
 * `area_id` 0x07。这些操作都只接收 handle 与标量，没有 descriptor，没有版本
 * 字段需要协商，因此不定义 ABI epoch。
 */

#define SYSCALL_CAP_CLOSE UINT64_C(0x7f000700)
#define SYSCALL_CAP_DUPLICATE UINT64_C(0x7f000701)
#define SYSCALL_CAP_REVOKE UINT64_C(0x7f000702)
#define SYSCALL_CAP_DERIVE UINT64_C(0x7f000703)
#define SYSCALL_CAP_MOVE UINT64_C(0x7f000704)
