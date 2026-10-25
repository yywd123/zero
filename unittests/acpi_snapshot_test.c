#include <stdint.h>

#include <acpi/table.h>
#include <kernel/acpi_snapshot.h>
#include <utils/memutils.h>

#include "test.h"

static void make_rsdp(uint8_t *bytes, size_t length, uint8_t revision,
		uint64_t xsdt_addr, uint64_t rsdt_addr) {
	memset(bytes, 0, length);
	struct acpi_rsdp *rsdp = (struct acpi_rsdp *)bytes;
	memcpy(rsdp->signature, "RSD PTR ", 8);
	rsdp->revision = revision;
	if(revision >= 2) {
		rsdp->length = (uint32_t)length;
		rsdp->xsdt_addr = xsdt_addr;
	}
	rsdp->rsdt_addr = (uint32_t)rsdt_addr;
	uint8_t checksum = 0;
	for(size_t i = 0; i < ACPI_RSDP_V1_SIZE; i++) checksum += bytes[i];
	rsdp->checksum = (uint8_t)(0 - checksum);
	if(revision >= 2) {
		checksum = 0;
		for(size_t i = 0; i < length; i++) checksum += bytes[i];
		rsdp->extended_checksum = (uint8_t)(0 - checksum);
	}
}

static void make_sdt(uint8_t *bytes, size_t length, const char signature[4]) {
	memset(bytes, 0, length);
	struct acpi_sdt_hdr *header = (struct acpi_sdt_hdr *)bytes;
	memcpy(header->signature, signature, 4);
	header->length = (uint32_t)length;
	header->revision = 2;
	memcpy(header->oemid, "ZERO  ", 6);
	memcpy(header->oem_table_id, "SNAPSHOT", 8);
	uint8_t checksum = 0;
	for(size_t i = 0; i < length; i++) checksum += bytes[i];
	header->checksum = (uint8_t)(0 - checksum);
}

static void make_xsdt(uint8_t *bytes, size_t length, uint32_t child) {
	make_sdt(bytes, length, "XSDT");
	memcpy(bytes + ACPI_SDT_HEADER_SIZE, &child, sizeof(child));
	struct acpi_sdt_hdr *header = (struct acpi_sdt_hdr *)bytes;
	header->checksum = 0;
	uint8_t checksum = 0;
	for(size_t i = 0; i < length; i++) checksum += bytes[i];
	header->checksum = (uint8_t)(0 - checksum);
}

bool acpi_snapshot_test(void) {
	uint8_t rsdp_bytes[sizeof(struct acpi_rsdp)];
	uint8_t xsdt_bytes[44];
	uint8_t sdt_bytes[64];
	make_rsdp(rsdp_bytes, sizeof(rsdp_bytes), 2, 0x2000, 0x2000);
	make_xsdt(xsdt_bytes, sizeof(xsdt_bytes), 0x3000);
	make_sdt(sdt_bytes, sizeof(sdt_bytes), "TEST");

	struct acpi_snapshot_source sources[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x3000, .rsdp = false },
	};
	const size_t expected = sizeof(struct acpi_snapshot_header)
		+ 40 + 48 + sizeof(sdt_bytes);
	size_t needed = 0;
	TEST_CHECK(acpi_snapshot_header_size()
		== sizeof(struct acpi_snapshot_header));
	TEST_CHECK(acpi_snapshot_measure(sources, 3, &needed) == 0);
	TEST_CHECK(needed == expected);

	_Alignas(8) uint8_t storage[sizeof(struct acpi_snapshot_header)
		+ 40 + 48 + 64];
	memset(storage, 0xaa, sizeof(storage));
	size_t written = 0;
	TEST_CHECK(acpi_snapshot_build(sources, 3, storage, sizeof(storage),
		&written) == 0);
	TEST_CHECK(written == expected);

	struct acpi_snapshot_header *header = (struct acpi_snapshot_header *)storage;
	TEST_CHECK(header->magic == ACPI_SNAPSHOT_MAGIC);
	TEST_CHECK(header->version == ACPI_SNAPSHOT_VERSION);
	TEST_CHECK(header->table_count == 3);
	TEST_CHECK(header->total_bytes == expected);
	TEST_CHECK(header->tables[0].orig_base == 0x1000);
	TEST_CHECK(header->tables[0].offset == sizeof(*header));
	TEST_CHECK(header->tables[0].length == sizeof(rsdp_bytes));
	TEST_CHECK(memcmp(header->tables[0].signature, "RSDP", 4) == 0);
	TEST_CHECK(header->tables[1].orig_base == 0x2000);
	TEST_CHECK(header->tables[1].offset == sizeof(*header) + 40);
	TEST_CHECK(header->tables[1].length == sizeof(xsdt_bytes));
	TEST_CHECK(memcmp(header->tables[1].signature, "XSDT", 4) == 0);
	TEST_CHECK(header->tables[2].orig_base == 0x3000);
	TEST_CHECK(header->tables[2].offset == sizeof(*header) + 40 + 48);
	TEST_CHECK(header->tables[2].length == sizeof(sdt_bytes));
	TEST_CHECK(memcmp(header->tables[2].signature, "TEST", 4) == 0);
	TEST_CHECK(memcmp(storage + header->tables[0].offset, rsdp_bytes,
		sizeof(rsdp_bytes)) == 0);
	TEST_CHECK(memcmp(storage + header->tables[1].offset, xsdt_bytes,
		sizeof(xsdt_bytes)) == 0);
	TEST_CHECK(memcmp(storage + header->tables[2].offset, sdt_bytes,
		sizeof(sdt_bytes)) == 0);
	for(size_t i = sizeof(rsdp_bytes); i < 40; i++)
		TEST_CHECK(storage[sizeof(*header) + i] == 0);

	/* RSDP 的根指针必须在同一目录里可命中。 */
	const struct acpi_rsdp *rsdp = (const struct acpi_rsdp *)rsdp_bytes;
	bool root_present = false;
	for(size_t i = 0; i < header->table_count; i++)
		if(header->tables[i].orig_base == rsdp->xsdt_addr
				&& memcmp(header->tables[i].signature, "XSDT", 4) == 0)
			root_present = true;
	TEST_CHECK(root_present);

	/* 页尾部必须清零，不能把调用方缓冲区的残留暴露给 root。 */
	_Alignas(8) uint8_t tail_storage[sizeof(storage) + 64];
	memset(tail_storage, 0xaa, sizeof(tail_storage));
	TEST_CHECK(acpi_snapshot_build(sources, 3, tail_storage,
		sizeof(tail_storage), &written) == 0);
	TEST_CHECK(written == expected);
	for(size_t i = expected; i < sizeof(tail_storage); i++)
		TEST_CHECK(tail_storage[i] == 0);

	/* 校验失败必须在写入前拒绝，不能留下半份快照。 */
	uint8_t bad_rsdp[sizeof(rsdp_bytes)];
	memcpy(bad_rsdp, rsdp_bytes, sizeof(bad_rsdp));
	bad_rsdp[8] ^= 0xff;
	struct acpi_snapshot_source bad_sources[] = {
		{ .bytes = bad_rsdp, .length = sizeof(bad_rsdp),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x3000, .rsdp = false },
	};
	written = 0x1234;
	memset(storage, 0x5a, sizeof(storage));
	TEST_CHECK(acpi_snapshot_build(bad_sources, 3, storage,
		sizeof(storage), &written) == -EINVAL);
	TEST_CHECK(storage[0] == 0x5a);
	TEST_CHECK(written == 0x1234);

	uint8_t bad_sdt[sizeof(sdt_bytes)];
	memcpy(bad_sdt, sdt_bytes, sizeof(bad_sdt));
	bad_sdt[40] ^= 0xff;
	struct acpi_snapshot_source bad_sdt_sources[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = bad_sdt, .length = sizeof(bad_sdt),
			.orig_base = 0x3000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(bad_sdt_sources, 3, &needed)
		== -EINVAL);

	uint8_t length_mismatch[sizeof(sdt_bytes)];
	memcpy(length_mismatch, sdt_bytes, sizeof(length_mismatch));
	((struct acpi_sdt_hdr *)length_mismatch)->length
		= (uint32_t)sizeof(length_mismatch) - 1;
	struct acpi_snapshot_source length_sources[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = length_mismatch, .length = sizeof(length_mismatch),
			.orig_base = 0x3000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(length_sources, 3, &needed)
		== -EINVAL);

	uint8_t bad_signature[sizeof(sdt_bytes)];
	memcpy(bad_signature, sdt_bytes, sizeof(bad_signature));
	bad_signature[0] = 0;
	struct acpi_sdt_hdr *bad_header = (struct acpi_sdt_hdr *)bad_signature;
	bad_header->checksum = 0;
	uint8_t signature_sum = 0;
	for(size_t i = 0; i < sizeof(bad_signature); i++) signature_sum += bad_signature[i];
	bad_header->checksum = (uint8_t)(0 - signature_sum);
	struct acpi_snapshot_source signature_sources[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = bad_signature, .length = sizeof(bad_signature),
			.orig_base = 0x3000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(signature_sources, 3, &needed)
		== -EINVAL);

	struct acpi_snapshot_source no_rsdp[] = {
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x3000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(no_rsdp, 2, &needed) == -EINVAL);

	struct acpi_snapshot_source two_rsdp[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x4000, .rsdp = true },
	};
	TEST_CHECK(acpi_snapshot_measure(two_rsdp, 2, &needed) == -EINVAL);

	struct acpi_snapshot_source duplicate[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x1000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(duplicate, 2, &needed) == -EINVAL);

	struct acpi_snapshot_source overlap[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x1010, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(overlap, 2, &needed) == -EINVAL);

	struct acpi_snapshot_source overflow[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = UINT64_MAX - 8, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(overflow, 2, &needed) == -EINVAL);

	/* 32 条目录记录（1 RSDP + 31 SDT）成功；第 33 条拒绝。 */
	struct acpi_snapshot_source boundary[ACPI_SNAPSHOT_MAX_TABLES + 1];
	boundary[0] = (struct acpi_snapshot_source) {
		.bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
		.orig_base = 0x1000, .rsdp = true,
	};
	for(size_t i = 1; i < ACPI_SNAPSHOT_MAX_TABLES; i++)
		boundary[i] = (struct acpi_snapshot_source) {
			.bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x4000 + i * 0x100, .rsdp = false,
		};
	TEST_CHECK(acpi_snapshot_measure(boundary, ACPI_SNAPSHOT_MAX_TABLES,
		&needed) == 0);
	boundary[ACPI_SNAPSHOT_MAX_TABLES] = (struct acpi_snapshot_source) {
		.bytes = sdt_bytes, .length = sizeof(sdt_bytes),
		.orig_base = 0x4000 + ACPI_SNAPSHOT_MAX_TABLES * 0x100,
		.rsdp = false,
	};
	TEST_CHECK(acpi_snapshot_measure(boundary,
		TEST_ARRAY_SIZE(boundary), &needed) == -ENOSPC);

	static uint8_t huge_sdt[ACPI_SNAPSHOT_MAX_BYTES];
	make_sdt(huge_sdt, sizeof(huge_sdt), "BIG ");
	struct acpi_snapshot_source huge[] = {
		{ .bytes = rsdp_bytes, .length = sizeof(rsdp_bytes),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = huge_sdt, .length = sizeof(huge_sdt),
			.orig_base = 0x2000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(huge, 2, &needed) == -ENOSPC);

	_Alignas(8) uint8_t small[32];
	memset(small, 0x5a, sizeof(small));
	TEST_CHECK(acpi_snapshot_build(sources, 3, small, sizeof(small),
		&written) == -ENOSPC);
	TEST_CHECK(small[0] == 0x5a);

	_Alignas(8) uint8_t unaligned[sizeof(storage) + 8];
	TEST_CHECK(acpi_snapshot_build(sources, 3, unaligned + 1,
		sizeof(storage), &written) == -EINVAL);

	_Alignas(8) uint8_t alias[1024];
	make_rsdp(alias, sizeof(struct acpi_rsdp), 2, 0x2000, 0x2000);
	struct acpi_snapshot_source alias_sources[] = {
		{ .bytes = alias, .length = sizeof(struct acpi_rsdp),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x3000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_build(alias_sources, 3, alias, sizeof(alias),
		&written) == -EINVAL);

	/* rev0 RSDP 只接受 20 字节；36 字节形态必须拒绝。 */
	uint8_t rev0[ACPI_RSDP_V1_SIZE];
	make_rsdp(rev0, sizeof(rev0), 0, 0, 0x2000);
	struct acpi_snapshot_source rev0_sources[] = {
		{ .bytes = rev0, .length = sizeof(rev0),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x3000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(rev0_sources, 3, &needed) == 0);

	uint8_t rev0_long[sizeof(rsdp_bytes)];
	make_rsdp(rev0_long, sizeof(rev0_long), 0, 0, 0x2000);
	struct acpi_snapshot_source rev0_long_sources[] = {
		{ .bytes = rev0_long, .length = sizeof(rev0_long),
			.orig_base = 0x1000, .rsdp = true },
		{ .bytes = xsdt_bytes, .length = sizeof(xsdt_bytes),
			.orig_base = 0x2000, .rsdp = false },
		{ .bytes = sdt_bytes, .length = sizeof(sdt_bytes),
			.orig_base = 0x3000, .rsdp = false },
	};
	TEST_CHECK(acpi_snapshot_measure(rev0_long_sources, 3, &needed)
		== -EINVAL);

	TEST_CHECK(acpi_snapshot_measure(NULL, 0, &needed) == -EINVAL);
	TEST_CHECK(acpi_snapshot_measure(sources, 3, NULL) == -EINVAL);
	TEST_CHECK(acpi_snapshot_build(sources, 3, NULL, 0, &written)
		== -EINVAL);
	TEST_CHECK(acpi_snapshot_build(sources, 3, storage, sizeof(storage),
		NULL) == -EINVAL);

	/* FADT DSDT 字段解析：优先 x_dsdt，其次 32-bit dsdt。 */
	uint8_t fadt[148];
	make_sdt(fadt, sizeof(fadt), "FACP");
	uint32_t dsdt32 = 0x1111;
	uint64_t dsdt64 = 0x2222333344445555ULL;
	memcpy(fadt + 40, &dsdt32, sizeof(dsdt32));
	memcpy(fadt + 140, &dsdt64, sizeof(dsdt64));
	uint64_t parsed = 0;
	TEST_CHECK(acpi_fadt_dsdt_extract(fadt, sizeof(fadt), &parsed) == 0);
	TEST_CHECK(parsed == dsdt64);

	uint64_t zero = 0;
	memcpy(fadt + 140, &zero, sizeof(zero));
	TEST_CHECK(acpi_fadt_dsdt_extract(fadt, sizeof(fadt), &parsed) == 0);
	TEST_CHECK(parsed == dsdt32);

	((struct acpi_sdt_hdr *)fadt)->revision = 1;
	memcpy(fadt + 140, &dsdt64, sizeof(dsdt64));
	TEST_CHECK(acpi_fadt_dsdt_extract(fadt, sizeof(fadt), &parsed) == 0);
	TEST_CHECK(parsed == dsdt32);

	memcpy(fadt + 40, &zero, sizeof(zero));
	TEST_CHECK(acpi_fadt_dsdt_extract(fadt, 44, &parsed) == -ENODEV);
	TEST_CHECK(acpi_fadt_dsdt_extract(fadt, 36, &parsed) == -EINVAL);
	TEST_CHECK(acpi_fadt_dsdt_extract(NULL, 148, &parsed) == -EINVAL);
	return true;
}
