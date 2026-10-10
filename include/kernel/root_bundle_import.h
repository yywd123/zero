#pragma once

#include <mm/memory_object.h>
#include <kernel/root_bundle_index.h>

/* BSP 一次性 move：成功后 importer 不再持有 creator；out 失败时不变。 */
typedef struct root_bundle_launch_source {
	memory_object_t *source;
	root_bundle_plan_t plan;
} root_bundle_launch_source_t;
int root_bundle_take_launch_source(root_bundle_launch_source_t *out);
/* 私有消费者：先 commit 清零，再逐页读取 sealed source，RX 最后 seal。
 * 成功交付未映射 creator；失败不发布 out，并 destroy 私有目标。 */
int root_bundle_create_segment(const root_bundle_launch_source_t *launch,
	size_t segment_index, memory_object_t **out);

/* BSP 独占 bootstrap owner；BUILDING 只保存 ledger identity，不分配 backing。 */
int root_bundle_capture_boot_source(void);
/* 仅在 CPU 初始化和成功 deny-all 后、scheduler/AP 启动前调用。 */
int root_bundle_import_isolated_source(void);
/* 调用方持有私有 sealed object 的 creator reference；只读逐页访问。 */
int root_bundle_source_read(const memory_object_t *source, size_t actual_bytes,
	size_t offset, uint8_t *destination, size_t length);
#ifdef ZERO_HOST_TEST
/* 仅准备 physical/direct-map fixture；run 执行与 target 相同的私有事务。 */
/* 已发布 source 时返回 -EBUSY，不丢弃 owner。 */
int root_bundle_import_host_test_reset(uintptr_t physical, size_t bytes);
int root_bundle_import_host_test_run(void);
memory_object_t *root_bundle_import_host_test_source(void);
int root_bundle_import_host_test_release(void);
#endif
