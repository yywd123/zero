#include "igfx_vbt.h"

#include <utils/memutils.h>

#define VBT_HEADER_MIN_SIZE 0x30U
#define VBT_BDB_HEADER_MIN_SIZE 0x16U
#define OPREGION_RVDA_OFFSET 0x3baU
#define OPREGION_RVDS_OFFSET 0x3c2U
#define OPREGION_MAILBOX5_OFFSET 0x1c00U
#define PCI_ROM_HEADER_MIN_SIZE 0x1cU
#define PCI_ROM_PCIR_MIN_SIZE 0x16U

static uint16_t read_le16(const uint8_t *bytes) {
	return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

static uint32_t read_le32(const uint8_t *bytes) {
	return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8
		| (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static uint64_t read_le64(const uint8_t *bytes) {
	return (uint64_t)read_le32(bytes)
		| (uint64_t)read_le32(bytes + 4) << 32;
}

static bool range_fits(size_t total, size_t offset, size_t length) {
	return offset <= total && length <= total - offset;
}

int igfx_vbt_validate(const void *data, size_t available,
	igfx_vbt_view_t *out) {
	if(!data || !out || available < VBT_HEADER_MIN_SIZE)
		return -EINVAL;

	const uint8_t *bytes = data;
	if(memcmp(bytes, "$VBT", 4) != 0) return -ENOENT;

	uint16_t version = read_le16(bytes + 0x14);
	uint16_t header_size = read_le16(bytes + 0x16);
	uint16_t vbt_size = read_le16(bytes + 0x18);
	uint32_t bdb_offset = read_le32(bytes + 0x1c);
	if(header_size < VBT_HEADER_MIN_SIZE || header_size > vbt_size
			|| vbt_size > available
			|| bdb_offset < header_size
			|| !range_fits(vbt_size, bdb_offset, VBT_BDB_HEADER_MIN_SIZE))
		return -EINVAL;

	const uint8_t *bdb = bytes + bdb_offset;
	if(memcmp(bdb, "BIOS_DATA_BLOCK ", 16) != 0) return -EINVAL;
	uint16_t bdb_version = read_le16(bdb + 0x10);
	uint16_t bdb_header_size = read_le16(bdb + 0x12);
	uint16_t bdb_size = read_le16(bdb + 0x14);
	if(bdb_header_size < VBT_BDB_HEADER_MIN_SIZE
			|| bdb_header_size > bdb_size
			|| !range_fits(vbt_size, bdb_offset, bdb_size))
		return -EINVAL;

	uint8_t checksum = 0;
	for(size_t i = 0; i < vbt_size; i++) checksum += bytes[i];
	*out = (igfx_vbt_view_t) {
		.bytes = bytes,
		.size = vbt_size,
		.version = version,
		.header_size = header_size,
		.bdb_offset = bdb_offset,
		.bdb_version = bdb_version,
		.checksum_ok = checksum == 0,
	};
	return 0;
}

int igfx_vbt_compare(const igfx_vbt_view_t *left,
	const igfx_vbt_view_t *right, igfx_vbt_compare_result_t *out) {
	if(!left || !right || !out || !left->bytes || !right->bytes)
		return -EINVAL;

	size_t common = left->size < right->size ? left->size : right->size;
	size_t first = common;
	for(size_t i = 0; i < common; i++) {
		if(left->bytes[i] != right->bytes[i]) {
			first = i;
			break;
		}
	}
	bool equal = first == common && left->size == right->size;
	*out = (igfx_vbt_compare_result_t) {
		.equal = equal,
		.left_size = left->size,
		.right_size = right->size,
		.first_difference = equal ? SIZE_MAX : first,
	};
	return 0;
}

uint64_t igfx_vbt_fingerprint(const igfx_vbt_view_t *view) {
	if(!view || !view->bytes) return 0;
	uint64_t hash = 14695981039346656037ULL;
	for(size_t i = 0; i < view->size; i++) {
		hash ^= view->bytes[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

int igfx_opregion_find_vbt(const void *data, size_t size,
	igfx_opregion_vbt_location_t *location, igfx_vbt_view_t *embedded) {
	if(!data || !location || !embedded || size < IGFX_OPREGION_SIZE)
		return -EINVAL;

	const uint8_t *bytes = data;
	if(memcmp(bytes, "IntelGraphicsMem", 16) != 0) return -ENOENT;
	uint8_t revision = bytes[0x15];
	uint8_t minor = bytes[0x16];
	uint8_t major = bytes[0x17];
	uint32_t mailboxes = read_le32(bytes + 0x58);

	uint64_t rvda = read_le64(bytes + OPREGION_RVDA_OFFSET);
	uint32_t rvds = read_le32(bytes + OPREGION_RVDS_OFFSET);
	if(major >= 2 && rvda != 0 && rvds >= VBT_HEADER_MIN_SIZE
			&& rvds <= IGFX_VBT_SIZE_MAX) {
		bool relative = major > 2 || (major == 2 && minor >= 1);
		if(!relative || rvda >= IGFX_OPREGION_SIZE) {
			*location = (igfx_opregion_vbt_location_t) {
				.kind = relative ? IGFX_OPREGION_VBT_RVDA_RELATIVE
					: IGFX_OPREGION_VBT_RVDA_ABSOLUTE,
				.major = major,
				.minor = minor,
				.revision = revision,
				.mailboxes = mailboxes,
				.address_or_offset = rvda,
				.available = rvds,
			};
			*embedded = (igfx_vbt_view_t){0};
			return 0;
		}
	}

	size_t capacity = (mailboxes & BIT(4))
		? OPREGION_MAILBOX5_OFFSET - IGFX_OPREGION_VBT_OFFSET
		: IGFX_OPREGION_SIZE - IGFX_OPREGION_VBT_OFFSET;
	int ret = igfx_vbt_validate(bytes + IGFX_OPREGION_VBT_OFFSET,
		capacity, embedded);
	if(ret != 0) return ret;
	*location = (igfx_opregion_vbt_location_t) {
		.kind = IGFX_OPREGION_VBT_MAILBOX4,
		.major = major,
		.minor = minor,
		.revision = revision,
		.mailboxes = mailboxes,
		.address_or_offset = IGFX_OPREGION_VBT_OFFSET,
		.available = capacity,
		.mailbox4_extended = !(mailboxes & BIT(4))
			&& embedded->size > OPREGION_MAILBOX5_OFFSET
				- IGFX_OPREGION_VBT_OFFSET,
	};
	return 0;
}

static int find_vbt_in_range(const uint8_t *bytes, size_t size,
	size_t begin, igfx_vbt_view_t *out, size_t *offset_out) {
	if(begin > size) return -EINVAL;
	for(size_t offset = begin; offset + 4 <= size; offset++) {
		if(memcmp(bytes + offset, "$VBT", 4) != 0) continue;
		if(igfx_vbt_validate(bytes + offset, size - offset, out) == 0) {
			*offset_out = offset;
			return 0;
		}
	}
	return -ENOENT;
}

int igfx_vbt_find(const void *data, size_t size, igfx_vbt_view_t *out,
	size_t *offset_out) {
	if(!data || !out || !offset_out) return -EINVAL;
	return find_vbt_in_range(data, size, 0, out, offset_out);
}

int igfx_pci_rom_find_vbt(const void *data, size_t size, uint16_t vendor,
	uint16_t device, igfx_vbt_view_t *out, size_t *offset_out) {
	if(!data || !out || !offset_out || size < PCI_ROM_HEADER_MIN_SIZE)
		return -EINVAL;

	const uint8_t *bytes = data;
	size_t image_offset = 0;
	while(range_fits(size, image_offset, PCI_ROM_HEADER_MIN_SIZE)) {
		const uint8_t *image = bytes + image_offset;
		if(image[0] != 0x55 || image[1] != 0xaa) return -ENOENT;
		uint16_t pcir_offset = read_le16(image + 0x18);
		if(!range_fits(size - image_offset, pcir_offset, PCI_ROM_PCIR_MIN_SIZE))
			return -EINVAL;
		const uint8_t *pcir = image + pcir_offset;
		if(memcmp(pcir, "PCIR", 4) != 0) return -EINVAL;
		size_t image_size = (size_t)read_le16(pcir + 0x10) * 512U;
		if(image_size == 0 || !range_fits(size, image_offset, image_size))
			return -EINVAL;

		if(read_le16(pcir + 4) == vendor && read_le16(pcir + 6) == device) {
			uint16_t hint = read_le16(image + 0x1a);
			if(hint < image_size
					&& igfx_vbt_validate(image + hint, image_size - hint, out) == 0) {
				*offset_out = image_offset + hint;
				return 0;
			}
			size_t relative;
			if(find_vbt_in_range(image, image_size, 0, out, &relative) == 0) {
				*offset_out = image_offset + relative;
				return 0;
			}
		}

		bool last = (pcir[0x15] & BIT(7)) != 0;
		if(last) break;
		image_offset += image_size;
	}
	return -ENOENT;
}
