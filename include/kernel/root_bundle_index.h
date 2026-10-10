#pragma once

/* Kernel 私有 experimental 索引契约；字段及预算 owner：
 * doc/implementation/root-bundle-index.md。不是 ELF parser 或 mapping API。 */
#define ROOT_BUNDLE_INDEX_MAGIC "ZEROBOOTINDEXEXP"
#define ROOT_BUNDLE_INDEX_HEADER_BYTES 80U
#define ROOT_BUNDLE_INDEX_SEGMENT_BYTES 40U
#define ROOT_BUNDLE_INDEX_MAX_SEGMENTS 8U
#define ROOT_BUNDLE_INDEX_MAX_BYTES 400U
#define ROOT_BUNDLE_MAX_BYTES (512ULL * 1024)
#define ROOT_BUNDLE_IMAGE_MAX_BYTES (128ULL * 1024)
#define ROOT_BUNDLE_STACK_MAX_BYTES (32ULL * 4096)
#define ROOT_BUNDLE_PAGE_BYTES 4096ULL
#define ROOT_BUNDLE_PROTECTION_R 4U
#define ROOT_BUNDLE_PROTECTION_RW 6U
#define ROOT_BUNDLE_PROTECTION_RX 5U

typedef struct root_bundle_segment {
	uint64_t source_offset;
	uint64_t file_bytes;
	uint64_t virtual_address;
	uint64_t memory_bytes;
	uint64_t mapping_bytes;
	uint32_t protection;
} root_bundle_segment_t;

typedef struct root_bundle_plan {
	uint32_t index_bytes;
	uint32_t segment_count;
	uint64_t bundle_bytes;
	uint64_t bundle_mapping_bytes;
	uint64_t entry;
	uint64_t stack_base;
	uint64_t stack_bytes;
	uint64_t stack_pointer;
	uint64_t bootstrap_address;
	uint64_t bundle_address;
	uint64_t image_mapping_bytes;
	root_bundle_segment_t segments[ROOT_BUNDLE_INDEX_MAX_SEGMENTS];
} root_bundle_plan_t;

typedef enum root_bundle_index_status {
	ROOT_BUNDLE_INDEX_OK = 0,
	ROOT_BUNDLE_INDEX_INVALID_ARGUMENT,
	ROOT_BUNDLE_INDEX_INPUT_INVALID,
} root_bundle_index_status_t;

/* index[0..index_readable_bytes) 是完整 bundle offset 0 的不可变可读前缀。
 * actual_bytes 是 importer 独立确认的实际 bundle 长度，不是 index buffer 大小；
 * 只读取已验证的索引（最多 400 bytes），不要求其余 bundle 连续可读。
 * 调用方须持有完整已 commit、NO_WRITE sealed source 的存活引用，并保证
 * 前缀与后续段 copy 同源、Kernel 写 alias 不再修改及 DMA 隔离；局部副本亦须同源。
 * 本函数不验证这些前置条件、physical tuple 或 ledger，也不证明段字节可读。
 * user_min/user_max 是 Kernel 实际窗口（上界不含），不能从 wire 获取。
 * 全部成功后才发布不含 borrowed pointer 的 plan；失败时 out 全字节保持原样。
 * out 必须是独立可写存储，不能与 index 重叠。无分配、copy、mapping 或硬件访问。 */
root_bundle_index_status_t root_bundle_index_verify(const uint8_t *index,
		size_t index_readable_bytes, size_t actual_bytes,
		uint64_t user_min, uint64_t user_max, root_bundle_plan_t *out);
