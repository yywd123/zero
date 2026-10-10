#pragma once

#include <stdint.h>

/*
 * Integration smoke supervisor 的地址与身份常量。
 *
 * 这组常量由两侧共享：kernel 侧的 arch adapter
 * （src/integration/tests/common_arch.c）用它们校验 bootstrap 块与 child 身份，
 * userspace guest（user/integration/）用它们组装镜像。
 *
 * 因此它们必须住在一个**不依赖 userspace service 头**的地方。否则
 * include/integration/smoke_supervisor.h 会把 <service/...> 传递地带进
 * kernel 编译单元 —— 那正是"内核不得定义 userspace 内部结构"这条边界要防的。
 *
 * guest 侧与 service 相关的声明（build_image / export_spawn_result 等）
 * 仍然在 <integration/smoke_supervisor.h>。
 */
#define INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE UINT64_C(0x534d4f4b45434844)
#define INTEGRATION_SMOKE_DOMAIN_HANDLE UINT64_C(0x100000001)
#define INTEGRATION_SMOKE_SUPERVISOR_PAYLOAD_VADDR UINT64_C(0x600000)
#define INTEGRATION_SMOKE_CHILD_CODE_VADDR UINT64_C(0x400000)
#define INTEGRATION_SMOKE_CHILD_BOOTSTRAP_VADDR UINT64_C(0x680000)
#define INTEGRATION_SMOKE_LOADER_STAGING_VADDR UINT64_C(0x700000)
#define INTEGRATION_SMOKE_PAYLOAD_MAX_SIZE (64U * 1024U)
