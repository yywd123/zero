#pragma once

#include <kernel/vtd_allowing_domain.h>

/*
 * VT-d allowing-domain 的 context table backend 适配层。
 *
 * 宿主测试注入 read/write/blocked/writeback/invalidate 回调；production 实现由
 * vtd.c 提供真实 context table 访问和寄存器 invalidation。该层只校验并编排
 * context entry 的旧 owner/readback 和后置条件，不重复 domain 生命周期状态机。
 */

typedef struct vtd_allowing_context_ops {
	int (*runtime_ready)(void *private, size_t unit);
	int (*read_context)(void *private, size_t unit, uint16_t requester_id,
		uint64_t *low, uint64_t *high);
	int (*write_context)(void *private, size_t unit, uint16_t requester_id,
		uint64_t low, uint64_t high);
	int (*blocked_context)(void *private, size_t unit, uint16_t requester_id,
		uint64_t *low, uint64_t *high);
	int (*writeback)(void *private, const void *virtual_address, size_t size);
	int (*invalidate_context)(void *private, size_t unit);
	int (*invalidate_iotlb)(void *private, size_t unit, uint16_t domain_id);
	void *private;
} vtd_allowing_context_ops_t;

typedef struct vtd_allowing_runtime {
	const vtd_activation_plan_t *plan;
	size_t unit;
	vtd_allowing_context_ops_t ops;
} vtd_allowing_runtime_t;

int vtd_allowing_runtime_backend_init(vtd_allowing_runtime_t *runtime,
		const vtd_activation_plan_t *plan, size_t unit,
		const vtd_allowing_context_ops_t *ops,
		vtd_allowing_backend_t *backend);

#ifndef ZERO_HOST_TEST
int vtd_runtime_allowing_runtime_init(vtd_allowing_runtime_t *runtime,
		const vtd_activation_plan_t *plan, size_t unit,
		vtd_allowing_backend_t *backend);
#endif
