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
		.root_resource_domain = 0x33,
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

static boot_attachment_fwtb_t sample_fwtb(void) {
	return (boot_attachment_fwtb_t) {
		.address = 0x800000,
		.bytes = 0x2000,
		.generation = 7,
		.table_count = 3,
		.flags = 0,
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

	/* IEEE 802.3 标准向量。 */
	TEST_CHECK(zero_experimental_construction_crc32("123456789", 9)
		== UINT32_C(0xcbf43926));

	/* BASE only。 */
	boot_attachment_base_t base = sample_base();
	TEST_CHECK(boot_attachment_build(&base, NULL, buffer, sizeof(buffer),
		&size) == 0);
	TEST_CHECK(size == 152);
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		== 0);
	zero_experimental_construction_bootstrap_facts_t facts = {0};
	const zero_experimental_construction_bootstrap_firmware_tables_payload_t
		*fwtb = (const void *)1;
	TEST_CHECK(zero_experimental_construction_bootstrap_open(buffer, size,
		&facts, &fwtb) == 0);
	TEST_CHECK(fwtb == NULL);
	TEST_CHECK(facts.process_self == base.process_self
		&& facts.thread_self == base.thread_self
		&& facts.root_resource_domain == base.root_resource_domain
		&& facts.bundle_address == base.bundle_address
		&& facts.audit_cookie == base.audit_cookie);

	/* BASE + FWTB。 */
	boot_attachment_fwtb_t fwtb_in = sample_fwtb();
	TEST_CHECK(boot_attachment_build(&base, &fwtb_in, buffer, sizeof(buffer),
		&size) == 0);
	TEST_CHECK(size == 224);
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		== 0);
	TEST_CHECK(zero_experimental_construction_bootstrap_open(buffer, size,
		&facts, &fwtb) == 0);
	TEST_CHECK(fwtb && fwtb->address == fwtb_in.address
		&& fwtb->bytes == fwtb_in.bytes
		&& fwtb->generation == fwtb_in.generation
		&& fwtb->table_count == fwtb_in.table_count);
	TEST_CHECK(zero_experimental_construction_bootstrap_find(buffer,
		ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_FWTB, NULL)
		== fwtb);

	/* ABSENT FWTB：address/bytes 必须为 0。 */
	boot_attachment_fwtb_t absent = {
		.flags = ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_FLAG_ABSENT,
	};
	TEST_CHECK(boot_attachment_build(&base, &absent, buffer, sizeof(buffer),
		&size) == 0);
	TEST_CHECK(zero_experimental_construction_bootstrap_open(buffer, size,
		&facts, &fwtb) == 0);
	TEST_CHECK(fwtb && fwtb->flags
		& ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_FLAG_ABSENT);

	/* 容量不足。 */
	TEST_CHECK(boot_attachment_build(&base, &fwtb_in, buffer, 223, &size)
		== -ENOSPC);

	/* 坏 CRC。 */
	TEST_CHECK(boot_attachment_build(&base, &fwtb_in, buffer, sizeof(buffer),
		&size) == 0);
	buffer[100] ^= 1;
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		!= 0);

	/* 坏 key / 重叠：重算 CRC 以隔离结构检查。 */
	TEST_CHECK(boot_attachment_build(&base, &fwtb_in, buffer, sizeof(buffer),
		&size) == 0);
	zero_experimental_construction_bootstrap_attachment_list_t *list
		= (void *)buffer;
	zero_experimental_construction_bootstrap_attachment_t *entries
		= (void *)(buffer + sizeof(*list));
	entries[1].key = ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_BASE;
	refresh_crc(buffer, size);
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		!= 0);

	TEST_CHECK(boot_attachment_build(&base, &fwtb_in, buffer, sizeof(buffer),
		&size) == 0);
	list = (void *)buffer;
	entries = (void *)(buffer + sizeof(*list));
	entries[1].offset = entries[0].offset;
	refresh_crc(buffer, size);
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer, size)
		!= 0);

	/* 旧 144 字节布局不能通过。 */
	memset(buffer, 0, sizeof(buffer));
	((zero_experimental_construction_production_bootstrap_t *)buffer)->magic
		= ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC;
	((zero_experimental_construction_production_bootstrap_t *)buffer)->size
		= ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE;
	TEST_CHECK(zero_experimental_construction_bootstrap_validate(buffer,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE) != 0);

	return true;
}
