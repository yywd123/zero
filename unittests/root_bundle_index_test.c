#include <kernel/root_bundle_index.h>
#include <kernel/address_space.h>
#include <string.h>
#include "test.h"

/* 只是"一个够大的样本"：内核不再有 bundle 字节预算，这个数字不参与判据。 */
#define SAMPLE_BYTES (512u * 1024u)

static void put32(uint8_t *p, uint32_t v) {
	for(unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void put64(uint8_t *p, uint64_t v) {
	for(unsigned i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void fixture(uint8_t *p, size_t size) {
	memset(p, 0, size);
	memcpy(p, ROOT_BUNDLE_INDEX_MAGIC, 16);
	put32(p + 16, 160);
	put32(p + 20, 2);
	put64(p + 24, size);
	put64(p + 32, 0x400000);
	put64(p + 40, 0x700000);
	put64(p + 48, 4096);
	put64(p + 56, 0x800000);
	put64(p + 64, 0x900000);
	put64(p + 80, 160);
	put64(p + 88, 16);
	put64(p + 96, 0x400000);
	put64(p + 104, 4096);
	put32(p + 112, 5);
	put64(p + 120, 176);
	put64(p + 128, 16);
	put64(p + 136, 0x401000);
	put64(p + 144, 4096);
	put32(p + 152, 6);
}

static bool expect_prefix(const char *name, const uint8_t *bytes, size_t size,
		size_t actual_bytes, uint64_t min, uint64_t max, root_bundle_index_status_t wanted) {
	root_bundle_plan_t out, before;
	memset(&out, 0xa5, sizeof(out));
	memcpy(&before, &out, sizeof(out));
	root_bundle_index_status_t got = root_bundle_index_verify(bytes, size, actual_bytes, min, max, &out);
	if(got != wanted || (got != ROOT_BUNDLE_INDEX_OK
			&& memcmp(&out, &before, sizeof(out)))) {
		fprintf(stderr, "root bundle case %s: expected=%d actual=%d; output preserved=%d\n",
			name, wanted, got, !memcmp(&out, &before, sizeof(out)));
		return false;
	}
	return true;
}

static bool expect(const char *name, const uint8_t *bytes, size_t size,
		uint64_t min, uint64_t max, root_bundle_index_status_t wanted) {
	return expect_prefix(name, bytes, size, size, min, max, wanted);
}

bool root_bundle_index_test(void) {
	uint8_t bytes[4096];
	root_bundle_plan_t plan;
	fixture(bytes, sizeof(bytes));
	TEST_CHECK(root_bundle_index_verify(bytes, sizeof(bytes), sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, &plan) == ROOT_BUNDLE_INDEX_OK);
	TEST_CHECK(plan.segment_count == 2 && plan.index_bytes == 160);
	TEST_CHECK(plan.entry == 0x400000 && plan.stack_pointer == 0x700ff0);
	TEST_CHECK(plan.image_mapping_bytes == 8192);
	TEST_CHECK(plan.segments[0].source_offset == 160);
	TEST_CHECK(plan.segments[0].file_bytes == 16 && plan.segments[0].memory_bytes == 4096);
	TEST_CHECK(plan.segments[0].virtual_address == 0x400000 && plan.segments[0].protection == 5);
	TEST_CHECK(plan.bundle_mapping_bytes == 4096 && plan.bundle_bytes == sizeof(bytes));
	TEST_CHECK(plan.stack_base == 0x700000 && plan.stack_bytes == 4096);
	TEST_CHECK(plan.bootstrap_address == 0x800000 && plan.bundle_address == 0x900000);
	TEST_CHECK(plan.segments[7].memory_bytes == 0);

	/* 索引读取只需 offset 0 的前缀，不要求 opaque bundle 连续可读。 */
	uint8_t index[160];
	memcpy(index, bytes, sizeof(index));
	TEST_CHECK(expect_prefix("index prefix with full bundle length", index, sizeof(index),
		sizeof(bytes), USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	TEST_CHECK(root_bundle_index_verify(index, sizeof(index), sizeof(bytes),
		USER_VADDR_MIN, USER_VADDR_MAX, &plan) == ROOT_BUNDLE_INDEX_OK);
	TEST_CHECK(plan.bundle_bytes == sizeof(bytes) && plan.bundle_mapping_bytes == 4096);
	for(size_t size = 0; size < sizeof(index); size++) {
		uint8_t short_index[size + 1];
		memcpy(short_index + 1, index, size);
		TEST_CHECK(expect_prefix("truncated index with valid bundle length", short_index + 1,
			size, sizeof(bytes), USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	}
	TEST_CHECK(expect_prefix("actual bundle shorter than index", index, sizeof(index),
		159, USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	TEST_CHECK(expect_prefix("actual bundle length mismatch", index, sizeof(index),
		4095, USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	put64(index + 24, SAMPLE_BYTES);
	put64(index + 80, SAMPLE_BYTES - 16);
	TEST_CHECK(expect_prefix("source eof uses actual bundle not prefix", index, sizeof(index),
		SAMPLE_BYTES, USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	put64(index + 80, SAMPLE_BYTES - 15);
	TEST_CHECK(expect_prefix("source past actual bundle eof", index, sizeof(index),
		SAMPLE_BYTES, USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	/* 没有字节预算：4 MiB 的 bundle 只要"索引自报 == 实际"且窗口装得下就通过。 */
	put64(index + 24, 4u * 1024u * 1024u);
	put64(index + 80, 4u * 1024u * 1024u - 16u);
	TEST_CHECK(expect_prefix("multi-megabyte bundle accepted", index, sizeof(index),
		4u * 1024u * 1024u, USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));

	TEST_CHECK(expect("null source", NULL, 4096, USER_VADDR_MIN, USER_VADDR_MAX,
		ROOT_BUNDLE_INDEX_INVALID_ARGUMENT));
	TEST_CHECK(root_bundle_index_verify(bytes, 4096, 4096, USER_VADDR_MIN, USER_VADDR_MAX,
		NULL) == ROOT_BUNDLE_INDEX_INVALID_ARGUMENT);
	const uint64_t bad_windows[][2] = {{0x20000, 0x10000}, {0x10000, 0x10000},
		{USER_VADDR_MIN + 1, USER_VADDR_MAX}, {USER_VADDR_MIN, USER_VADDR_MAX - 1}};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(bad_windows); i++)
		TEST_CHECK(expect("bad kernel window", bytes, 4096, bad_windows[i][0],
			bad_windows[i][1], ROOT_BUNDLE_INDEX_INVALID_ARGUMENT));
	/* 每一种截断使用真正只有该长度的可读副本，不以长缓冲区掩盖越界读取。 */
	for(size_t size = 0; size < 160; size++) {
		uint8_t short_bytes[size + 1];
		memcpy(short_bytes + 1, bytes, size);
		TEST_CHECK(expect("truncated", short_bytes + 1, size, USER_VADDR_MIN,
			USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	}
	for(unsigned i = 0; i < 16; i++) {
		bytes[i] ^= 0x80;
		TEST_CHECK(expect("magic", bytes, sizeof(bytes), USER_VADDR_MIN,
			USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
		bytes[i] ^= 0x80;
	}

	/* 所有 mutation 均从合法二段布局重建；晚期失败也必须保持 out 全字节。 */
	const struct { const char *name; unsigned offset; unsigned width; uint64_t value; } bad[] = {
		{"count zero", 20, 4, 0}, {"count nine", 20, 4, 9},
		{"count wrap", 20, 4, UINT32_MAX}, {"index short", 16, 4, 159},
		{"index extension", 16, 4, 161}, {"index huge", 16, 4, UINT32_MAX},
		{"bundle length short", 24, 8, 4095}, {"bundle length long", 24, 8, 4097},
		{"header reserved", 72, 8, 1}, {"segment reserved", 156, 4, 1},
		{"memory zero", 104, 8, 0}, {"file exceeds memory", 88, 8, 4097},
		{"source in index", 80, 8, 159}, {"source at eof", 80, 8, 4096},
		{"source past eof", 80, 8, 4097}, {"source wraps", 80, 8, UINT64_MAX - 7},
		{"source end past eof", 80, 8, 4081},
		{"roundup wraps", 104, 8, UINT64_MAX},
		{"segment end wraps", 96, 8, UINT64_MAX - 4095},
		{"segment unaligned", 96, 8, 0x400001},
		{"segment below min", 136, 8, USER_VADDR_MIN - 4096},
		{"segment at max", 136, 8, USER_VADDR_MAX},
		{"entry bss", 32, 8, 0x400010}, {"entry padding", 32, 8, 0x400fff},
		{"entry rw", 32, 8, 0x401000}, {"entry before rx", 32, 8, 0x3fffff},
		{"entry stack", 32, 8, 0x700000}, {"entry bundle", 32, 8, 0x900000},
		{"entry bootstrap", 32, 8, 0x800000},
		{"stack zero", 48, 8, 0}, {"stack subpage", 48, 8, 4095},
		{"stack over budget", 48, 8, 32 * 4096 + 4096},
		{"stack unaligned", 40, 8, 0x700001},
		{"stack below min", 40, 8, USER_VADDR_MIN - 4096},
		{"stack end wraps", 40, 8, UINT64_MAX - 4095},
		{"bootstrap unaligned", 56, 8, 0x800001},
		{"bootstrap at max", 56, 8, USER_VADDR_MAX},
		{"bundle unaligned", 64, 8, 0x900001},
		{"bundle end wraps", 64, 8, UINT64_MAX - 4095},
		{"segment overlap", 136, 8, 0x400000},
		{"segment page tail overlap", 104, 8, 4097},
		{"segment stack overlap", 136, 8, 0x700000},
		{"segment bootstrap overlap", 136, 8, 0x800000},
		{"segment bundle overlap", 136, 8, 0x900000},
		{"stack bootstrap overlap", 56, 8, 0x700000},
		{"stack bundle overlap", 64, 8, 0x700000},
		{"bootstrap bundle overlap", 64, 8, 0x800000},
	};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(bad); i++) {
		fixture(bytes, sizeof(bytes));
		if(bad[i].width == 4) put32(bytes + bad[i].offset, bad[i].value);
		else put64(bytes + bad[i].offset, bad[i].value);
		TEST_CHECK(expect(bad[i].name, bytes, sizeof(bytes), USER_VADDR_MIN,
			USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	}
	const uint32_t flags[] = {0, 1, 2, 3, 7, 8, 0x80000005};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(flags); i++) {
		fixture(bytes, sizeof(bytes));
		put32(bytes + 152, flags[i]);
		TEST_CHECK(expect("protection", bytes, sizeof(bytes), USER_VADDR_MIN,
			USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	}

	fixture(bytes, sizeof(bytes));
	put64(bytes + 104, 17);
	put64(bytes + 32, 0x400020);
	TEST_CHECK(expect("entry in actual page padding", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	fixture(bytes, sizeof(bytes));
	put64(bytes + 128, 0);
	put64(bytes + 144, 0);
	TEST_CHECK(expect("empty segment page range", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	fixture(bytes, sizeof(bytes));
	put64(bytes + 88, 0);
	TEST_CHECK(expect("pure bss entry", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	fixture(bytes, sizeof(bytes));
	put64(bytes + 128, 0);
	put64(bytes + 120, UINT64_MAX); /* 空 source 无需解释 offset。 */
	put32(bytes + 152, 4);
	TEST_CHECK(expect("pure bss R", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	fixture(bytes, sizeof(bytes));
	put64(bytes + 120, 160);
	TEST_CHECK(expect("shared source independent copy", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	fixture(bytes, sizeof(bytes));
	put64(bytes + 32, 0x40000f);
	put64(bytes + 80, 4080);
	TEST_CHECK(expect("last file byte and source eof", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	fixture(bytes, sizeof(bytes));
	put64(bytes + 136, USER_VADDR_MAX - 4096);
	put64(bytes + 144, 4097);
	TEST_CHECK(expect("rounded end exceeds kernel max", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	put64(bytes + 144, 4096);
	TEST_CHECK(expect("exclusive max endpoint", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	put64(bytes + 136, USER_VADDR_MIN);
	TEST_CHECK(expect("min endpoint", bytes, sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	TEST_CHECK(expect("kernel narrowed window", bytes, sizeof(bytes), 0x20000,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));

	fixture(bytes, sizeof(bytes));
	/* 段大小同样没有字节预算：界只有窗口和页取整。 */
	put64(bytes + 144, 31 * 4096);
	put64(bytes + 48, 32 * 4096);
	TEST_CHECK(root_bundle_index_verify(bytes, sizeof(bytes), sizeof(bytes), USER_VADDR_MIN,
		USER_VADDR_MAX, &plan) == ROOT_BUNDLE_INDEX_OK);
	TEST_CHECK(plan.image_mapping_bytes == 32 * 4096);
	TEST_CHECK(plan.stack_pointer == 0x720000 - 16);
	put64(bytes + 144, 31 * 4096 + 1);
	TEST_CHECK(expect("segment rounded up without byte budget", bytes, sizeof(bytes),
		USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));

	/* 512 KiB 的真实 buffer、最大段表、无序段与完整 bundle 页尾冲突。 */
	static uint8_t large[SAMPLE_BYTES + 1];
	fixture(large, SAMPLE_BYTES);
	put32(large + 16, 400);
	put32(large + 20, 8);
	for(unsigned i = 0; i < 8; i++) {
		uint8_t *record = large + 80 + 40 * i;
		put64(record, 400);
		put64(record + 8, 1);
		put64(record + 16, 0x400000 + (7 - i) * 4096);
		put64(record + 24, 1);
		put32(record + 32, i == 7 ? 5 : 4);
		put32(record + 36, 0);
	}
	TEST_CHECK(root_bundle_index_verify(large, SAMPLE_BYTES, SAMPLE_BYTES, USER_VADDR_MIN,
		USER_VADDR_MAX, &plan) == ROOT_BUNDLE_INDEX_OK);
	TEST_CHECK(plan.segment_count == 8 && plan.index_bytes == 400);
	TEST_CHECK(plan.image_mapping_bytes == 8 * 4096);
	TEST_CHECK(plan.bundle_mapping_bytes == SAMPLE_BYTES);
	uint8_t max_index[ROOT_BUNDLE_INDEX_MAX_BYTES];
	memcpy(max_index, large, sizeof(max_index));
	TEST_CHECK(root_bundle_index_verify(max_index, sizeof(max_index), SAMPLE_BYTES,
		USER_VADDR_MIN, USER_VADDR_MAX, &plan) == ROOT_BUNDLE_INDEX_OK);
	TEST_CHECK(plan.bundle_bytes == SAMPLE_BYTES && plan.segment_count == 8);
	TEST_CHECK(expect_prefix("max index truncated", max_index, sizeof(max_index) - 1,
		SAMPLE_BYTES, USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	/* 索引自报比实际小一个字节：判据是"自报 == 实际"，不是"别超预算"。 */
	put64(large + 24, sizeof(large) - 1);
	TEST_CHECK(expect("declared size disagrees with actual", large, sizeof(large),
		USER_VADDR_MIN, USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	fixture(large, 4097);
	TEST_CHECK(root_bundle_index_verify(large, 4097, 4097, USER_VADDR_MIN,
		USER_VADDR_MAX, &plan) == ROOT_BUNDLE_INDEX_OK);
	TEST_CHECK(plan.bundle_mapping_bytes == 8192);
	put64(large + 56, 0x901000);
	TEST_CHECK(expect("bundle padding conflict", large, 4097, USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));
	fixture(large, 4097);
	put64(large + 64, USER_VADDR_MAX - 4096);
	TEST_CHECK(expect("bundle rounded window", large, 4097, USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_INPUT_INVALID));

	/* 仅一段且 buffer 地址不对齐也合法，不依赖 C struct layout。 */
	fixture(large + 1, 4096);
	put32(large + 1 + 16, 120);
	put32(large + 1 + 20, 1);
	TEST_CHECK(expect("one segment unaligned bytes", large + 1, 4096, USER_VADDR_MIN,
		USER_VADDR_MAX, ROOT_BUNDLE_INDEX_OK));
	printf("root bundle index: %zu table mutations; truncation/magic/budgets/plan checks PASS\n",
		TEST_ARRAY_SIZE(bad));
	return true;
}
