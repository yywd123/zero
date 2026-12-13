#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <kernel/boot_attachment.h>
#include <zero/experimental/construction.h>

#include "test.h"

static boot_attachment_base_t sample_base(void) {
	return (boot_attachment_base_t) {
		.process_self = 0x11,
		.thread_self = 0x22,
		.root_quota_domain = 0x33,
		.boot_timestamp_ns = 0x44,
		.boot_generation = 1,
		.page_size = 4096,
		.user_vaddr_min = 0x1000,
		.user_vaddr_max = 0x7ffffffff000,
		.audit_cookie = 0x55,
		.bundle_address = 0x400000,
		.bundle_bytes = 0x1000,
	};
}

static void refresh_crc(uint8_t *buffer, size_t size) {
	zero_experimental_construction_bootstrap_attachment_list_t *list
		= (void *)buffer;
	list->crc32 = zero_experimental_construction_bootstrap_crc(buffer, size);
}

bool bootstrap_attachment_test(void) {
	_Alignas(8) uint8_t buffer[4096];
	size_t size = 0;

	TEST_CHECK(zero_experimental_construction_crc32("123456789", 9)
		== UINT32_C(0xcbf43926));

	/* BASE only。 */
	boot_attachment_base_t base = sample_base();
	TEST_CHECK(boot_attachment_build(&base, NULL, NULL, buffer, sizeof(buffer),
		&size) == 0);
	TEST_CHECK(size == 152);
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		== 0);
	zero_experimental_construction_bootstrap_facts_t facts = {0};
	TEST_CHECK(zero_experimental_construction_bootstrap_open(buffer, size,
		&facts) == 0);
	TEST_CHECK(facts.process_self == base.process_self
		&& facts.thread_self == base.thread_self
		&& facts.root_quota_domain == base.root_quota_domain
		&& facts.bundle_address == base.bundle_address
		&& facts.audit_cookie == base.audit_cookie);

	/* BASE + FWMW：window handle、region_count、RSDP physical 原样交付。 */
	boot_attachment_fwmem_t fwmem_in = {
		.handle = 0x1234,
		.region_count = 2,
		.rsdp_physical = 0x7fea0000,
	};
	TEST_CHECK(boot_attachment_build(&base, &fwmem_in, NULL, buffer, sizeof(buffer),
		&size) == 0);
	TEST_CHECK(size == boot_attachment_size(true, false));
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		== 0);
	const zero_experimental_construction_bootstrap_firmware_window_payload_t
		*fwmem = zero_experimental_construction_bootstrap_find(buffer,
			ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_FWMW, NULL);
	TEST_CHECK(fwmem && fwmem->handle == fwmem_in.handle
		&& fwmem->region_count == fwmem_in.region_count
		&& fwmem->rsdp_physical == fwmem_in.rsdp_physical
		&& !(fwmem->flags
			& ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_FLAG_ABSENT));
	TEST_CHECK(boot_attachment_build(&base, &fwmem_in, NULL, buffer,
		boot_attachment_size(true, false) - 1, &size) == -ENOSPC);

	/* 坏 CRC。 */
	TEST_CHECK(boot_attachment_build(&base, &fwmem_in, NULL, buffer, sizeof(buffer),
		&size) == 0);
	buffer[100] ^= 1;
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		!= 0);

	/* 坏 key / 重叠：重算 CRC 以隔离结构检查。 */
	TEST_CHECK(boot_attachment_build(&base, &fwmem_in, NULL, buffer, sizeof(buffer),
		&size) == 0);
	zero_experimental_construction_bootstrap_attachment_list_t *list
		= (void *)buffer;
	zero_experimental_construction_bootstrap_attachment_t *entries
		= (void *)(buffer + sizeof(*list));
	entries[1].key = ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_BASE;
	refresh_crc(buffer, size);
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		!= 0);

	TEST_CHECK(boot_attachment_build(&base, &fwmem_in, NULL, buffer, sizeof(buffer),
		&size) == 0);
	list = (void *)buffer;
	entries = (void *)(buffer + sizeof(*list));
	entries[1].offset = entries[0].offset;
	refresh_crc(buffer, size);
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		!= 0);

	/* BASE + FWMW + RPRT：自述槽位的地址与容量原样交付，且按 key 可查。 */
	boot_attachment_report_t report_in = {
		.address = 0x700000, .capacity = 16384,
	};
	TEST_CHECK(boot_attachment_build(&base, &fwmem_in, &report_in, buffer,
		boot_attachment_size(true, true), &size) == 0);
	TEST_CHECK(size == boot_attachment_size(true, true));
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		== 0);
	uint64_t report_address = 0, report_capacity = 0;
	TEST_CHECK(zero_experimental_construction_bootstrap_root_report(buffer, size,
		&report_address, &report_capacity) == 0);
	TEST_CHECK(report_address == report_in.address
		&& report_capacity == report_in.capacity);
	/* 缺 RPRT 不是错误：调用方按“没有槽位”处理。 */
	TEST_CHECK(zero_experimental_construction_bootstrap_root_report(buffer, size,
		NULL, &report_capacity) != 0);
	TEST_CHECK(boot_attachment_build(&base, &fwmem_in, NULL, buffer,
		boot_attachment_size(true, false), &size) == 0);
	TEST_CHECK(zero_experimental_construction_bootstrap_root_report(buffer, size,
		&report_address, &report_capacity) != 0);

	/* 旧 144 字节布局不能通过。 */
	memset(buffer, 0, sizeof(buffer));
	uint32_t old_magic = UINT32_C(0x5a424e44);
	uint32_t old_size = 144;
	memcpy(buffer, &old_magic, sizeof(old_magic));
	memcpy(buffer + 8, &old_size, sizeof(old_size));
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer,
		old_size) != 0);

	return true;
}
