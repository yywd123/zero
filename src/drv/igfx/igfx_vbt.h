#pragma once

#define IGFX_VBT_SIZE_MAX (1024U * 1024U)
#define IGFX_OPREGION_SIZE 0x2000U
#define IGFX_OPREGION_VBT_OFFSET 0x400U

typedef struct igfx_vbt_view {
	const uint8_t *bytes;
	size_t size;
	uint16_t version;
	uint16_t header_size;
	uint32_t bdb_offset;
	uint16_t bdb_version;
	bool checksum_ok;
} igfx_vbt_view_t;

typedef struct igfx_vbt_compare_result {
	bool equal;
	size_t left_size;
	size_t right_size;
	size_t first_difference;
} igfx_vbt_compare_result_t;

typedef enum igfx_opregion_vbt_kind {
	IGFX_OPREGION_VBT_NONE = 0,
	IGFX_OPREGION_VBT_RVDA_ABSOLUTE,
	IGFX_OPREGION_VBT_RVDA_RELATIVE,
	IGFX_OPREGION_VBT_MAILBOX4,
} igfx_opregion_vbt_kind_t;

typedef struct igfx_opregion_vbt_location {
	igfx_opregion_vbt_kind_t kind;
	uint8_t major;
	uint8_t minor;
	uint8_t revision;
	uint32_t mailboxes;
	uint64_t address_or_offset;
	size_t available;
	bool mailbox4_extended;
} igfx_opregion_vbt_location_t;

int igfx_vbt_validate(const void *data, size_t available,
	igfx_vbt_view_t *out);
int igfx_vbt_find(const void *data, size_t size, igfx_vbt_view_t *out,
	size_t *offset_out);
int igfx_vbt_compare(const igfx_vbt_view_t *left,
	const igfx_vbt_view_t *right, igfx_vbt_compare_result_t *out);
uint64_t igfx_vbt_fingerprint(const igfx_vbt_view_t *view);

int igfx_opregion_find_vbt(const void *data, size_t size,
	igfx_opregion_vbt_location_t *location, igfx_vbt_view_t *embedded);
int igfx_pci_rom_find_vbt(const void *data, size_t size, uint16_t vendor,
	uint16_t device, igfx_vbt_view_t *out, size_t *offset_out);
