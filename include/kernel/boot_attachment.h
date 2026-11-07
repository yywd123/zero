#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * Kernel-side builder for the construction ABI epoch 3 bootstrap
 * attachment_list. The layout itself is owned by
 * include/zero/experimental/construction.h; this header only carries the
 * inputs production_init needs.
 */

typedef struct boot_attachment_base {
	uint64_t process_self;
	uint64_t thread_self;
	uint64_t root_resource_domain;
	uint64_t boot_timestamp_ns;
	uint64_t boot_generation;
	uint64_t page_size;
	uint64_t user_vaddr_min;
	uint64_t user_vaddr_max;
	uint64_t audit_cookie;
	uint64_t bundle_address;
	uint64_t bundle_bytes;
} boot_attachment_base_t;

typedef struct boot_attachment_fwtb {
	uint64_t address;
	uint64_t bytes;
	uint64_t generation;
	uint32_t table_count;
	uint32_t flags;
} boot_attachment_fwtb_t;

typedef struct boot_attachment_fwmem {
	uint64_t handle;
	uint32_t region_count;
	uint32_t flags;
	uint64_t rsdp_physical;
} boot_attachment_fwmem_t;

/*
 * 成功返回 0，并把完整 list 字节数写入 *out_size。fwtb/fwmem 为 NULL 时
 * 不写对应 entry。capacity 不足或输入非法时返回 -EINVAL/-ENOSPC，不写部分输出。
 */
int boot_attachment_build(const boot_attachment_base_t *base,
		const boot_attachment_fwtb_t *fwtb,
		const boot_attachment_fwmem_t *fwmem,
		void *buffer, size_t capacity, size_t *out_size);

/* list 的逻辑字节数；与 build 的布局计算保持同一来源。 */
size_t boot_attachment_size(bool with_fwtb, bool with_fwmem);
