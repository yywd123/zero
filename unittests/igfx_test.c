#include "../src/drv/igfx/igfx_gmbus.h"
#include "../src/drv/igfx/igfx_vbt.h"

#include <string.h>

#include "test.h"

static bool gmbus_test(void) {
	TEST_CHECK(gmbus_ddi_port_valid(GMBUS0_PORT_DDI_B));
	TEST_CHECK(gmbus_ddi_port_valid(GMBUS0_PORT_DDI_C));
	TEST_CHECK(gmbus_ddi_port_valid(GMBUS0_PORT_DDI_D));
	TEST_CHECK(!gmbus_ddi_port_valid(0));
	TEST_CHECK(!gmbus_ddi_port_valid(1));
	TEST_CHECK(!gmbus_ddi_port_valid(2));
	TEST_CHECK(!gmbus_ddi_port_valid(3));
	TEST_CHECK(!gmbus_ddi_port_valid(7));

	TEST_CHECK(gmbus_read_command_make(0x50, 0x00, 128)
		== 0x6e8000a1U);
	TEST_CHECK(gmbus_read_command_make(0x50, 0x80, 128)
		== 0x6e8080a1U);

	return true;
}

static void write_le16(uint8_t *bytes, uint16_t value) {
	bytes[0] = value;
	bytes[1] = value >> 8;
}

static void write_le32(uint8_t *bytes, uint32_t value) {
	write_le16(bytes, value);
	write_le16(bytes + 2, value >> 16);
}

static void write_le64(uint8_t *bytes, uint64_t value) {
	write_le32(bytes, value);
	write_le32(bytes + 4, value >> 32);
}

static void make_vbt(uint8_t *bytes, size_t size, uint8_t marker) {
	memset(bytes, 0, size);
	memcpy(bytes, "$VBT", 4);
	write_le16(bytes + 0x14, 0x0201);
	write_le16(bytes + 0x16, 0x30);
	write_le16(bytes + 0x18, size);
	write_le32(bytes + 0x1c, 0x30);
	memcpy(bytes + 0x30, "BIOS_DATA_BLOCK ", 16);
	write_le16(bytes + 0x40, 221);
	write_le16(bytes + 0x42, 0x16);
	write_le16(bytes + 0x44, size - 0x30);
	bytes[size - 1] = marker;
	uint8_t sum = 0;
	for(size_t i = 0; i < size; i++) sum += bytes[i];
	bytes[0x1a] -= sum;
}

static bool vbt_format_test(void) {
	uint8_t bytes[128];
	make_vbt(bytes, sizeof(bytes), 0x5a);
	igfx_vbt_view_t view;
	TEST_CHECK(igfx_vbt_validate(bytes, sizeof(bytes), &view) == 0);
	TEST_CHECK(view.size == sizeof(bytes));
	TEST_CHECK(view.version == 0x0201);
	TEST_CHECK(view.bdb_version == 221);
	TEST_CHECK(view.checksum_ok);

	uint8_t changed[sizeof(bytes)];
	memcpy(changed, bytes, sizeof(changed));
	changed[0] = '!';
	TEST_CHECK(igfx_vbt_validate(changed, sizeof(changed), &view) == -ENOENT);

	memcpy(changed, bytes, sizeof(changed));
	write_le16(changed + 0x18, sizeof(changed) + 1);
	TEST_CHECK(igfx_vbt_validate(changed, sizeof(changed), &view) == -EINVAL);

	memcpy(changed, bytes, sizeof(changed));
	changed[sizeof(changed) - 1] ^= 1;
	TEST_CHECK(igfx_vbt_validate(changed, sizeof(changed), &view) == 0);
	TEST_CHECK(!view.checksum_ok);
	return true;
}

static bool vbt_compare_test(void) {
	uint8_t left_bytes[128], right_bytes[128];
	make_vbt(left_bytes, sizeof(left_bytes), 0x11);
	make_vbt(right_bytes, sizeof(right_bytes), 0x11);
	igfx_vbt_view_t left, right;
	TEST_CHECK(igfx_vbt_validate(left_bytes, sizeof(left_bytes), &left) == 0);
	TEST_CHECK(igfx_vbt_validate(right_bytes, sizeof(right_bytes), &right) == 0);
	igfx_vbt_compare_result_t comparison;
	TEST_CHECK(igfx_vbt_compare(&left, &right, &comparison) == 0);
	TEST_CHECK(comparison.equal);
	TEST_CHECK(comparison.first_difference == SIZE_MAX);

	right_bytes[0x50] ^= 1;
	TEST_CHECK(igfx_vbt_validate(right_bytes, sizeof(right_bytes), &right) == 0);
	TEST_CHECK(igfx_vbt_compare(&left, &right, &comparison) == 0);
	TEST_CHECK(!comparison.equal);
	TEST_CHECK(comparison.first_difference == 0x50);
	TEST_CHECK(igfx_vbt_fingerprint(&left) != igfx_vbt_fingerprint(&right));

	uint8_t container[256];
	memset(container, 0xa5, sizeof(container));
	memcpy(container + 64, left_bytes, sizeof(left_bytes));
	size_t offset;
	TEST_CHECK(igfx_vbt_find(container, sizeof(container), &right, &offset) == 0);
	TEST_CHECK(offset == 64);
	TEST_CHECK(right.size == sizeof(left_bytes));
	return true;
}

static bool opregion_test(void) {
	uint8_t opregion[IGFX_OPREGION_SIZE];
	memset(opregion, 0, sizeof(opregion));
	memcpy(opregion, "IntelGraphicsMem", 16);
	opregion[0x15] = 3;
	opregion[0x16] = 0;
	opregion[0x17] = 2;
	write_le32(opregion + 0x58, BIT(3) | BIT(4));
	make_vbt(opregion + IGFX_OPREGION_VBT_OFFSET, 128, 0x22);
	igfx_opregion_vbt_location_t location;
	igfx_vbt_view_t view;
	TEST_CHECK(igfx_opregion_find_vbt(opregion, sizeof(opregion), &location,
		&view) == 0);
	TEST_CHECK(location.kind == IGFX_OPREGION_VBT_MAILBOX4);
	TEST_CHECK(location.major == 2 && location.minor == 0
		&& location.revision == 3);
	TEST_CHECK(view.size == 128);

	write_le32(opregion + 0x58, BIT(2));
	write_le64(opregion + 0x3ba, 0x2400);
	write_le32(opregion + 0x3c2, 4096);
	opregion[0x16] = 1;
	TEST_CHECK(igfx_opregion_find_vbt(opregion, sizeof(opregion), &location,
		&view) == 0);
	TEST_CHECK(location.kind == IGFX_OPREGION_VBT_RVDA_RELATIVE);
	TEST_CHECK(location.address_or_offset == 0x2400);
	TEST_CHECK(location.available == 4096);

	write_le64(opregion + 0x3ba, 0x100);
	memset(opregion + IGFX_OPREGION_VBT_OFFSET, 0, 128);
	TEST_CHECK(igfx_opregion_find_vbt(opregion, sizeof(opregion), &location,
		&view) != 0);
	return true;
}

static bool pci_rom_test(void) {
	uint8_t rom[1024];
	memset(rom, 0, sizeof(rom));
	rom[0] = 0x55;
	rom[1] = 0xaa;
	write_le16(rom + 0x18, 0x40);
	write_le16(rom + 0x1a, 0x80);
	memcpy(rom + 0x40, "PCIR", 4);
	write_le16(rom + 0x44, 0x8086);
	write_le16(rom + 0x46, 0x1912);
	write_le16(rom + 0x50, 2);
	rom[0x55] = BIT(7);
	make_vbt(rom + 0x80, 128, 0x33);
	igfx_vbt_view_t view;
	size_t offset;
	TEST_CHECK(igfx_pci_rom_find_vbt(rom, sizeof(rom), 0x8086, 0x1912,
		&view, &offset) == 0);
	TEST_CHECK(offset == 0x80);
	TEST_CHECK(view.size == 128);
	TEST_CHECK(igfx_pci_rom_find_vbt(rom, sizeof(rom), 0x8086, 0x1234,
		&view, &offset) == -ENOENT);
	return true;
}

bool igfx_test(void) {
	TEST_CHECK(gmbus_test());
	TEST_CHECK(vbt_format_test());
	TEST_CHECK(vbt_compare_test());
	TEST_CHECK(opregion_test());
	TEST_CHECK(pci_rom_test());
	return true;
}
