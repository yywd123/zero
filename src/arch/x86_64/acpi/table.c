#include <acpi/table.h>
#include <kernel/acpi_snapshot.h>

#include <boot/environment.h>
#include <kernel/log.h>
#include <kernel/paging.h>
#include <mm/vmem.h>
#include <utils/memutils.h>

#define ACPI_TABLE_MAX_LENGTH (16U * 1024U * 1024U)

struct acpi_table_ref {
	const void *ptr;
	size_t length;
	uint64_t physical;
};

static uint64_t g_rsdp_physical;
static const void *g_rsdp;
static size_t g_rsdp_length;
static const void *g_root;
static uint64_t g_root_physical;
static size_t g_root_length;
static size_t g_root_entries;
static size_t g_root_entry_size;
static struct acpi_table_ref g_tables[ACPI_MAX_TABLES];
static size_t g_table_count;
static bool g_ready;

static bool acpi_checksum_valid(const void *table, size_t length) {
	const uint8_t *bytes = table;
	uint8_t checksum = 0;
	for(size_t i = 0; i < length; i++) checksum += bytes[i];
	return checksum == 0;
}

int acpi_validate_rsdp(const struct acpi_rsdp *rsdp, size_t mapped_size) {
	static const char signature[8] = { 'R', 'S', 'D', ' ', 'P', 'T', 'R', ' ' };
	if(!rsdp || mapped_size < ACPI_RSDP_V1_SIZE
			|| memcmp(rsdp->signature, signature, sizeof(signature)) != 0
			|| !acpi_checksum_valid(rsdp, ACPI_RSDP_V1_SIZE))
		return -EINVAL;

	if(rsdp->revision == 0) return 0;
	if(rsdp->revision < 2 || mapped_size < sizeof(*rsdp)
			|| rsdp->length < sizeof(*rsdp)
			|| rsdp->length > mapped_size
			|| !acpi_checksum_valid(rsdp, rsdp->length))
		return -EINVAL;
	return 0;
}

uint64_t acpi_rsdp_physical(void) {
	return g_rsdp_physical;
}

/*
 * 把一张物理表映射为只读视图。长度取自表头，必须完整落在 direct map 窗口内，
 * 并通过校验和；返回的表指针在 Kernel 生命周期内有效。
 */
static int acpi_map_table(uint64_t physical, const void **out, size_t *out_length) {
	if(!out || !out_length || physical == 0
			|| !paging_physical_range_in_direct_map_window(
				(uintptr_t)physical, ACPI_SDT_HEADER_SIZE))
		return -EINVAL;

	const struct acpi_sdt_hdr *header =
		(const struct acpi_sdt_hdr *)vmem_higher_half((uintptr_t)physical);
	size_t length = header->length;
	if(length < ACPI_SDT_HEADER_SIZE || length > ACPI_TABLE_MAX_LENGTH
			|| !paging_physical_range_in_direct_map_window(
				(uintptr_t)physical, length))
		return -EINVAL;
	if(!acpi_checksum_valid(header, length))
		return -EINVAL;

	*out = header;
	*out_length = length;
	return 0;
}

static int acpi_index_tables(void) {
	size_t count = g_root_entries;
	if(count > ACPI_MAX_TABLES) count = ACPI_MAX_TABLES;
	for(size_t i = 0; i < count; i++) {
		uint64_t physical;
		if(g_root_entry_size == sizeof(uint64_t))
			physical = ((const struct acpi_xsdt *)g_root)->entries[i];
		else
			physical = ((const struct acpi_rsdt *)g_root)->entries[i];

		const void *table;
		size_t length;
		int ret = acpi_map_table(physical, &table, &length);
		if(ret != 0) {
			printk("acpi: skipping invalid table at 0x%lx: %d\n",
				(unsigned long)physical, ret);
			continue;
		}
		g_tables[g_table_count].ptr = table;
		g_tables[g_table_count].length = length;
		g_tables[g_table_count].physical = physical;
		g_table_count++;
	}
	return g_table_count ? 0 : -ENODEV;
}

struct acpi_boot_context {
	const void *rsdp;
	uint64_t physical;
	size_t length;
};

static int acpi_import_firmware_tables(void *consumer_private,
		const boot_firmware_table_query_ops_t *queries,
		boot_query_scope_t *scope) {
	struct acpi_boot_context *context = consumer_private;
	boot_firmware_table_view_t view;
	int ret = queries->find(scope, BOOT_FIRMWARE_TABLE_ACPI_RSDP, &view);
	if(ret != 0) return ret;
	if(view.lifetime != BOOT_VIEW_PERSISTENT
			|| acpi_validate_rsdp(view.bytes, view.byte_length) != 0)
		return -EINVAL;
	context->rsdp = view.bytes;
	context->physical = view.physical_start;
	context->length = view.byte_length;
	return 0;
}

int acpi_tables_init(void) {
	g_ready = false;
	g_root = NULL;
	g_root_entries = 0;
	g_root_entry_size = 0;
	g_table_count = 0;
	g_rsdp = NULL;
	g_rsdp_length = 0;
	g_rsdp_physical = 0;
	g_root_physical = 0;
	g_root_length = 0;

	struct acpi_boot_context context = {0};
	int ret = boot_env_with_firmware_tables(acpi_import_firmware_tables,
		&context);
	if(ret != 0 || !context.rsdp || context.length < ACPI_RSDP_V1_SIZE)
		return ret != 0 ? ret : -EINVAL;

	const struct acpi_rsdp *rsdp = context.rsdp;
	g_rsdp_physical = context.physical;
	g_rsdp = context.rsdp;
	g_rsdp_length = rsdp->revision >= 2 ? rsdp->length : ACPI_RSDP_V1_SIZE;

	uint64_t root_physical;
	if(rsdp->revision >= 2 && rsdp->xsdt_addr != 0) {
		root_physical = rsdp->xsdt_addr;
		g_root_entry_size = sizeof(uint64_t);
	} else if(rsdp->rsdt_addr != 0) {
		root_physical = rsdp->rsdt_addr;
		g_root_entry_size = sizeof(uint32_t);
	} else {
		return -EINVAL;
	}

	const void *root;
	size_t root_length;
	ret = acpi_map_table(root_physical, &root, &root_length);
	if(ret != 0) return ret;

	const struct acpi_sdt_hdr *header = root;
	const char *expected = g_root_entry_size == sizeof(uint64_t)
		? "XSDT" : "RSDT";
	if(memcmp(header->signature, expected, 4) != 0) return -EINVAL;

	g_root = root;
	g_root_physical = root_physical;
	g_root_length = root_length;
	g_root_entries = (root_length - ACPI_SDT_HEADER_SIZE) / g_root_entry_size;

	ret = acpi_index_tables();
	if(ret != 0) return ret;

	g_ready = true;
	printk("acpi: %lu tables indexed\n", (unsigned long)g_table_count);
	return 0;
}

int acpi_table_find(const char signature[4], const void **table,
		size_t *length) {
	if(!g_ready || !signature || !table || !length) return -ENODEV;
	for(size_t i = 0; i < g_table_count; i++) {
		const struct acpi_sdt_hdr *header = g_tables[i].ptr;
		if(memcmp(header->signature, signature, 4) != 0) continue;
		*table = g_tables[i].ptr;
		*length = g_tables[i].length;
		return 0;
	}
	return -ENOENT;
}

size_t acpi_table_count(void) {
	return g_table_count;
}

int acpi_fadt_dsdt_extract(const void *fadt, size_t length,
		uint64_t *out_physical) {
	if(!fadt || !out_physical || length < 44)
		return -EINVAL;
	*out_physical = 0;
	const uint8_t *bytes = fadt;
	const struct acpi_sdt_hdr *header = fadt;
	uint64_t x_dsdt = 0;
	if(header->revision >= 2 && length >= 148)
		memcpy(&x_dsdt, bytes + 140, sizeof(x_dsdt));
	if(x_dsdt != 0) {
		*out_physical = x_dsdt;
		return 0;
	}
	uint32_t dsdt = 0;
	memcpy(&dsdt, bytes + 40, sizeof(dsdt));
	if(dsdt == 0)
		return -ENODEV;
	*out_physical = dsdt;
	return 0;
}

int acpi_fadt_dsdt_physical(uint64_t *out_physical) {
	if(!out_physical)
		return -EINVAL;
	*out_physical = 0;
	const void *fadt;
	size_t length;
	int ret = acpi_table_find("FACP", &fadt, &length);
	if(ret != 0) return ret;
	return acpi_fadt_dsdt_extract(fadt, length, out_physical);
}

int acpi_snapshot_from_tables(void *buffer, size_t capacity, size_t *out_bytes) {
	if(!g_ready || !g_rsdp || !g_rsdp_length || !g_root || !g_root_length
			|| !g_root_physical)
		return -ENODEV;
	if(!buffer || !out_bytes)
		return -EINVAL;

	struct acpi_snapshot_source sources[ACPI_MAX_TABLES + 3];
	size_t count = 0;
	sources[count++] = (struct acpi_snapshot_source) {
		.bytes = g_rsdp,
		.length = g_rsdp_length,
		.orig_base = g_rsdp_physical,
		.rsdp = true,
	};
	/* RSDP 的根指针必须先能在目录里命中，否则 OSL 第一步就走出快照。 */
	sources[count++] = (struct acpi_snapshot_source) {
		.bytes = g_root,
		.length = g_root_length,
		.orig_base = g_root_physical,
		.rsdp = false,
	};
	for(size_t i = 0; i < g_table_count; i++) {
		sources[count++] = (struct acpi_snapshot_source) {
			.bytes = g_tables[i].ptr,
			.length = g_tables[i].length,
			.orig_base = g_tables[i].physical,
			.rsdp = false,
		};
	}

	/* FADT 引用的 DSDT 不在 XSDT 里；uACPI 命名空间需要它。 */
	uint64_t dsdt_physical = 0;
	int ret = acpi_fadt_dsdt_physical(&dsdt_physical);
	if(ret != 0) return ret;
	bool dsdt_present = false;
	for(size_t i = 0; i < count; i++)
		if(sources[i].orig_base == dsdt_physical) {
			dsdt_present = true;
			break;
		}
	if(!dsdt_present) {
		const void *dsdt;
		size_t dsdt_length;
		ret = acpi_map_table(dsdt_physical, &dsdt, &dsdt_length);
		if(ret != 0) return ret;
		sources[count++] = (struct acpi_snapshot_source) {
			.bytes = dsdt,
			.length = dsdt_length,
			.orig_base = dsdt_physical,
			.rsdp = false,
		};
	}
	if(count > ACPI_SNAPSHOT_MAX_TABLES) {
		printk("acpi: snapshot skipped: %lu records > %u\n",
			(unsigned long)count, ACPI_SNAPSHOT_MAX_TABLES);
		return -ENOSPC;
	}
	return acpi_snapshot_build(sources, count, buffer, capacity, out_bytes);
}
