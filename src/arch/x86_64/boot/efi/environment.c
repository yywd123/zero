#include <boot/efi_environment.h>

#include <efi/protocols.h>

#include <acpi/table.h>
#include <boot/environment.h>
#include <kernel/io.h>
#include <kernel/machine_conf.h>
#include <kernel/paging.h>
#include <kernel/root_bundle_index.h>

#include <mm/pmem.h>
#include <mm/vmem.h>

#include <utils/encoding.h>
#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <utils/sort.h>

#define BOOT_LOAD_OPTIONS_MAX_BYTES (64 * MEM_1K)
#define BOOT_PAYLOAD_MAX_BYTES (64 * MEM_1K)
#define EFI_MEMORY_MAP_MAX_SIZE (16 * MEM_1M)
#define EFI_MEMORY_MAP_SLACK_DESCRIPTORS 8
#define EFI_MEMORY_MAP_MAX_RETRIES 16
#define EFI_MEMORY_DESCRIPTOR_MIN_SIZE                                         \
	offsetof(efi_memory_descriptor_t, reserved)
#define EFI_BOOTSTRAP_PHYS_LIMIT (512ULL * MEM_1G)

static const char empty_command_line[] = "";
#ifdef QEMU_INTEGRATION_TEST
#define RUNTIME_PAYLOAD_MAX_BYTES (64 * MEM_1K)
static const char16_t integration_manifest_path[] = {
	'\\', 'E', 'F', 'I', '\\', 'Z', 'E', 'R', 'O', '\\',
	'T', 'E', 'S', 'T', '.', 'M', 'F', 0,
};
static const char16_t integration_runtime_payload_path[] = {
	'\\', 'E', 'F', 'I', '\\', 'Z', 'E', 'R', 'O', '\\',
	'R', 'I', 'N', 'G', '3', '.', 'B', 'I', 'N', 0,
};
#endif
#if defined(VTD_DENY_ALL_ACTIVATION) && !defined(QEMU_INTEGRATION_TEST)
static const char16_t production_root_bundle_path[] = {
	'\\', 'E', 'F', 'I', '\\', 'Z', 'E', 'R', 'O', '\\',
	'R', 'O', 'O', 'T', '.', 'B', 'N', 'D', 0,
};
#endif
typedef struct efi_boot_memory_snapshot {
	efi_memory_descriptor_t *map;
	size_t map_size;
	size_t descriptor_size;
	size_t entry_count;
	uint32_t descriptor_version;
} efi_boot_memory_snapshot_t;

typedef struct efi_boot_context {
	efi_handle_t image_handle;
	efi_system_table_t *system_table;
	efi_boot_services_t *boot_services;
	efi_runtime_services_t *runtime_services;
	efi_loaded_image_protocol_t *loaded_image;
	efi_boot_memory_snapshot_t memory_snapshot;
	efi_memory_descriptor_t *final_map_buffer;
	size_t final_map_capacity;
	uint64_t final_map_page_count;
} efi_boot_context_t;

static_assert(sizeof(efi_boot_context_t) <= BOOT_ENV_PROVIDER_PRIVATE_CAPACITY,
	"EFI provider context exceeds boot-env storage");

static int efi_provider_prepare_memory(void *provider_private);
static int efi_provider_for_each_memory(void *provider_private,
																				boot_memory_entry_callback_t callback,
																				void *callback_private);

static const boot_env_provider_ops_t efi_provider_ops = {
		.prepare_memory = efi_provider_prepare_memory,
		.for_each_memory = efi_provider_for_each_memory,
};

static bool efi_validate_table(const void *table, uint64_t signature,
		size_t min_size) {
	if(!table) return false;
	const efi_table_header_t *header = table;
	return header->signature == signature && header->table_size >= min_size;
}

static int efi_context_init(efi_boot_context_t *context,
		efi_handle_t image_handle, efi_system_table_t *system_table) {
	if(!context || !image_handle
			|| !efi_validate_table(system_table, EFI_SYSTEM_TABLE_SIGNATURE,
				sizeof(*system_table))
			|| !efi_validate_table(system_table->boot_services,
				EFI_BOOT_SERVICES_SIGNATURE,
				sizeof(*system_table->boot_services))
			|| !efi_validate_table(system_table->runtime_services,
				EFI_RUNTIME_SERVICES_SIGNATURE,
				sizeof(*system_table->runtime_services)))
		return -EINVAL;
	*context = (efi_boot_context_t) {
		.image_handle = image_handle,
		.system_table = system_table,
		.boot_services = system_table->boot_services,
		.runtime_services = system_table->runtime_services,
	};
	guid_t loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
	efi_status_t status = context->boot_services->open_protocol(image_handle,
		&loaded_image_guid, (void **)&context->loaded_image, NULL, NULL,
		EFI_OPEN_PROTOCOL_GET_PROTOCOL);
	return EFI_ERROR(status) || !context->loaded_image ? -ENODEV : 0;
}

static int efi_allocate_below(void *allocator_private,
															uintptr_t max_address,
															uint64_t page_count,
															boot_resource_kind_t kind,
															boot_resource_reclaim_policy_t reclaim_policy,
															uintptr_t *out_physical) {
	efi_boot_context_t *context = allocator_private;
	if(!out_physical || page_count == 0)
		return -EINVAL;
	if(boot_env_allocations_sealed())
		return -EPERM;
	*out_physical = max_address;
	USING(context->boot_services->allocate_pages, allocate_pages);
	efi_status_t status = allocate_pages(EfiAllocateMaxAddress,
																			 EfiLoaderData,
																			 page_count,
																			 (void **)out_physical);
	if(EFI_ERROR(status))
		return -ENOMEM;
	int ret = boot_env_resource_register(*out_physical,
																			 page_count,
																			 kind,
																			 reclaim_policy,
																			 NULL);
	if(ret != 0) {
		context->boot_services->free_pages((void *)*out_physical,
																									page_count);
		return ret;
	}
	return 0;
}

static int efi_allocate_at(void *allocator_private,
													 uintptr_t physical_start,
													 uint64_t page_count,
													 boot_resource_kind_t kind,
													 boot_resource_reclaim_policy_t reclaim_policy) {
	efi_boot_context_t *context = allocator_private;
	USING(context->boot_services->allocate_pages, allocate_pages);
	USING(context->boot_services->free_pages, free_pages);

	if((physical_start & MEM_4KMASK) != 0 || page_count == 0)
		return -EINVAL;
	if(boot_env_allocations_sealed())
		return -EPERM;

	uintptr_t allocated = physical_start;
	efi_status_t status = allocate_pages(EfiAllocateAddress,
																			 EfiLoaderData,
																			 page_count,
																			 (void **)&allocated);
	if(EFI_ERROR(status))
		return -ENOMEM;
	if(allocated != physical_start)
		return -EIO;
	int ret = boot_env_resource_register(allocated,
																			 page_count,
																			 kind,
																			 reclaim_policy,
																			 NULL);
	if(ret != 0) {
		free_pages((void *)allocated, page_count);
		return ret;
	}
	return 0;
}

static const boot_page_allocator_ops_t efi_page_allocator = {
		.allocate_below = efi_allocate_below,
		.allocate_at = efi_allocate_at,
};

static bool efi_memory_is_manageable(uint32_t type) {
	return type == EfiConventionalMemory || type == EfiBootServicesCode
				 || type == EfiBootServicesData || type == EfiLoaderCode
				 || type == EfiLoaderData;
}

static int efi_validate_bootstrap_prerequisites(void) {
	if(io_rdmsr(MSR_IA32_PAT) != X86_PAT_STANDARD)
		return -ENOTSUP;
	uintptr_t cr3;
	asm volatile("mov %%cr3, %0" : "=r"(cr3));
	if((cr3 & MEM_4KMASK) != 0
		 || (cr3 >> g_machine_conf.physical_address_bits) != 0)
		return -ENOTSUP;
	const uint64_t *root = (const uint64_t *)cr3;
	if(!(root[0] & BIT(0)))
		return -ENOTSUP;
	uintptr_t root0_table;
	if(!paging_entry_phys_addr(root[0], MEM_4K, false, &root0_table)
			|| root0_table >= EFI_BOOTSTRAP_PHYS_LIMIT)
		return -ENOTSUP;
	return 0;
}

static int efi_allocate_final_map_buffer(efi_boot_context_t *context) {
	USING(context->boot_services->allocate_pages, allocate_pages);

	if(context->final_map_buffer)
		return -EALREADY;
	context->final_map_capacity = EFI_MEMORY_MAP_MAX_SIZE;
	context->final_map_page_count =
		context->final_map_capacity >> MEM_4KSHIFT;
	uintptr_t physical = EFI_BOOTSTRAP_PHYS_LIMIT - 1;
	efi_status_t status = allocate_pages(EfiAllocateMaxAddress,
																			 EfiLoaderData,
														 context->final_map_page_count,
																			 (void **)&physical);
	if(EFI_ERROR(status))
		return -ENOMEM;
	context->final_map_buffer = (efi_memory_descriptor_t *)physical;
	return 0;
}

static int efi_audit_preliminary_memory_map(efi_boot_context_t *context) {
	USING(context->boot_services->get_memory_map, get_memory_map);

	size_t map_size = context->final_map_capacity;
	uint64_t map_key;
	size_t descriptor_size;
	uint32_t descriptor_version;
	efi_status_t status = get_memory_map(&map_size,
														 context->final_map_buffer,
																			 &map_key,
																			 &descriptor_size,
																			 &descriptor_version);
	(void)map_key;
	(void)descriptor_version;
	if(status != EFI_SUCCESS || descriptor_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
		 || map_size == 0 || map_size % descriptor_size != 0)
		return status == EFI_BUFFER_TOO_SMALL ? -E2BIG : -EINVAL;
	for(size_t i = 0; i < map_size / descriptor_size; ++i) {
		efi_memory_descriptor_t descriptor = {0};
		memcpy(&descriptor,
				 (uint8_t *)context->final_map_buffer + i * descriptor_size,
					 EFI_MEMORY_DESCRIPTOR_MIN_SIZE);
		if(descriptor.number_of_pages > (UINT64_MAX >> MEM_4KSHIFT))
			return -EOVERFLOW;
		uint64_t length = descriptor.number_of_pages << MEM_4KSHIFT;
		if(descriptor.physical_start > UINT64_MAX - length)
			return -EOVERFLOW;
		uint64_t end = descriptor.physical_start + length;
		if((efi_memory_is_manageable(descriptor.type)
				|| (descriptor.attribute & EFI_MEMORY_RUNTIME))
			 && (length == 0 || end > EFI_BOOTSTRAP_PHYS_LIMIT))
			return -ENOTSUP;
	}
	return 0;
}

static bool efi_memory_map_cmp_gt(const void *left, const void *right) {
	const efi_memory_descriptor_t *a = left;
	const efi_memory_descriptor_t *b = right;
	return a->physical_start > b->physical_start;
}

int efi_boot_memory_map_validate(const void *map,
																 size_t descriptor_size,
																 size_t entry_count,
																 uint8_t physical_address_bits,
																 size_t *bad_index) {
	if(bad_index)
		*bad_index = 0;
	if(!map || entry_count == 0
		 || descriptor_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
		 || descriptor_size > SIZE_MAX / entry_count || physical_address_bits < 32
		 || physical_address_bits > 52)
		return -EINVAL;

	uint64_t physical_limit = 1ULL << physical_address_bits;
	uint64_t previous_end = 0;
	bool have_previous_range = false;
	for(size_t i = 0; i < entry_count; ++i) {
		efi_memory_descriptor_t descriptor = {0};
		memcpy(&descriptor,
					 (const uint8_t *)map + i * descriptor_size,
					 EFI_MEMORY_DESCRIPTOR_MIN_SIZE);
		if(bad_index)
			*bad_index = i;
		if((descriptor.physical_start & MEM_4KMASK) != 0
			 || descriptor.physical_start >= physical_limit)
			return -EINVAL;
		if(descriptor.number_of_pages > (UINT64_MAX >> MEM_4KSHIFT))
			return -EOVERFLOW;
		uint64_t length = descriptor.number_of_pages << MEM_4KSHIFT;
		if(length > physical_limit - descriptor.physical_start)
			return -EOVERFLOW;
		if(length == 0)
			continue;
		uint64_t end = descriptor.physical_start + length;
		if(have_previous_range && descriptor.physical_start < previous_end)
			return -EINVAL;
		previous_end = end;
		have_previous_range = true;
	}
	return 0;
}

int efi_boot_runtime_map_prepare(void *map,
																 size_t descriptor_size,
																 size_t entry_count,
																 uint8_t physical_address_bits,
																 uintptr_t direct_map_limit,
																 size_t *bad_index) {
	if(bad_index)
		*bad_index = 0;
	if(!map || entry_count == 0
		 || descriptor_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
		 || descriptor_size > SIZE_MAX / entry_count || physical_address_bits < 32
		 || physical_address_bits > 52 || direct_map_limit == 0)
		return -EINVAL;

	uint64_t physical_limit = 1ULL << physical_address_bits;
	for(size_t i = 0; i < entry_count; ++i) {
		uint8_t *raw = (uint8_t *)map + i * descriptor_size;
		efi_memory_descriptor_t descriptor = {0};
		memcpy(&descriptor, raw, EFI_MEMORY_DESCRIPTOR_MIN_SIZE);
		if(bad_index)
			*bad_index = i;
		if((descriptor.physical_start & MEM_4KMASK) != 0
			 || descriptor.physical_start >= physical_limit)
			return -EINVAL;
		if(descriptor.number_of_pages > (UINT64_MAX >> MEM_4KSHIFT))
			return -EOVERFLOW;
		uint64_t length = descriptor.number_of_pages << MEM_4KSHIFT;
		if(length > physical_limit - descriptor.physical_start)
			return -EOVERFLOW;
		uint64_t end = descriptor.physical_start + length;
		bool needs_direct_map = efi_memory_is_manageable(descriptor.type)
														|| (descriptor.attribute & EFI_MEMORY_RUNTIME) != 0;
		if(needs_direct_map
			 && (length == 0 || descriptor.physical_start >= direct_map_limit
					 || end > direct_map_limit))
			return -ERANGE;

		uint64_t virtual_start = 0;
		if(descriptor.attribute & EFI_MEMORY_RUNTIME)
			virtual_start = vmem_higher_half(descriptor.physical_start);
		memcpy(raw + offsetof(efi_memory_descriptor_t, virtual_start),
					 &virtual_start,
					 sizeof(virtual_start));
	}
	return 0;
}

static int efi_capture_command_line(efi_boot_context_t *context,
														const char **out_command_line,
																		size_t *out_length,
																		uintptr_t *out_physical,
																		uint64_t *out_page_count) {
	efi_loaded_image_protocol_t *loaded_image = context->loaded_image;
	if(!loaded_image || !out_command_line || !out_length || !out_physical
		 || !out_page_count)
		return -EINVAL;
	if(loaded_image->load_options_size == 0) {
		*out_command_line = empty_command_line;
		*out_length = 0;
		*out_physical = 0;
		*out_page_count = 0;
		return 0;
	}
	if(!loaded_image->load_options
		 || (loaded_image->load_options_size % sizeof(uint16_t)) != 0)
		return -EINVAL;

	size_t code_units = loaded_image->load_options_size / sizeof(uint16_t);
	const uint16_t *ucs2 = loaded_image->load_options;
	if(code_units > 0 && ucs2[code_units - 1] == 0)
		--code_units;
	if(code_units > BOOT_LOAD_OPTIONS_MAX_BYTES / sizeof(uint16_t)
		 || code_units > INT32_MAX)
		return -E2BIG;
	for(size_t i = 0; i < code_units; ++i)
		if(ucs2[i] == 0)
			return -EINVAL;

	int decoded_length =
			encoding_ucs2_to_utf8(ucs2, (int)code_units, NULL, INT32_MAX);
	if(decoded_length < 0)
		return -EINVAL;
	if((size_t)decoded_length > BOOT_LOAD_OPTIONS_MAX_BYTES)
		return -E2BIG;

	size_t output_size = (size_t)decoded_length + 1;
	uint64_t page_count = math_roundup(output_size, MEM_4K) >> MEM_4KSHIFT;
	char *buffer = NULL;
	USING(context->boot_services->allocate_pages, allocate_pages);
	efi_status_t status = allocate_pages(EfiAllocateAnyPages,
																			 EfiLoaderData,
																			 page_count,
																			 (void **)&buffer);
	if(EFI_ERROR(status) || !buffer)
		return -ENOMEM;

	int actual_length =
			encoding_ucs2_to_utf8(ucs2, (int)code_units, buffer, decoded_length);
	if(actual_length != decoded_length) {
		(void)context->boot_services->free_pages(buffer, page_count);
		return -EINVAL;
	}
	buffer[decoded_length] = 0;
	*out_command_line = buffer;
	*out_length = (size_t)decoded_length;
	*out_physical = (uintptr_t)buffer;
	*out_page_count = page_count;
	return 0;
}

#if defined(QEMU_INTEGRATION_TEST) || defined(VTD_DENY_ALL_ACTIVATION)
static int efi_file_size(efi_boot_context_t *context,
		efi_file_protocol_t *file, size_t maximum_bytes, size_t *out_size) {
	if(!context || !file || !file->get_info || maximum_bytes == 0 || !out_size)
		return -EINVAL;
	guid_t info_guid = EFI_FILE_INFO_GUID;
	size_t info_size = 0;
	efi_status_t status = file->get_info(file, &info_guid, &info_size, NULL);
	if(status != EFI_BUFFER_TOO_SMALL
			|| info_size < sizeof(efi_file_info_header_t)
			|| info_size > 64 * MEM_1K)
		return -EINVAL;
	void *buffer = NULL;
	status = context->boot_services->allocate_pool(EfiLoaderData,
		info_size, &buffer);
	if(EFI_ERROR(status) || !buffer) return -ENOMEM;
	size_t actual_size = info_size;
	status = file->get_info(file, &info_guid, &actual_size, buffer);
	int ret = 0;
	if(EFI_ERROR(status) || actual_size > info_size
			|| actual_size < sizeof(efi_file_info_header_t)) ret = -EIO;
	else {
		const efi_file_info_header_t *info = buffer;
		if(info->size < sizeof(*info) || info->size > actual_size
				|| info->file_size == 0 || info->file_size > maximum_bytes
				|| info->file_size > SIZE_MAX) ret = -EINVAL;
		else *out_size = (size_t)info->file_size;
	}
	(void)context->boot_services->free_pool(buffer);
	return ret;
}

static int efi_capture_fixed_file(efi_boot_context_t *context,
		const char16_t *path, size_t maximum_bytes,
		const void **out_bytes, size_t *out_length, uintptr_t *out_physical,
		uint64_t *out_page_count) {
	if(!context || !context->loaded_image || !path || maximum_bytes == 0
			|| maximum_bytes > SIZE_MAX - MEM_4K || !out_bytes || !out_length
			|| !out_physical || !out_page_count)
		return -EINVAL;
	guid_t filesystem_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
	efi_simple_file_system_protocol_t *filesystem = NULL;
	efi_status_t status = context->boot_services->open_protocol(
		context->loaded_image->device_handle, &filesystem_guid,
		(void **)&filesystem, context->image_handle, NULL,
		EFI_OPEN_PROTOCOL_GET_PROTOCOL);
	if(EFI_ERROR(status) || !filesystem || !filesystem->open_volume)
		return -ENODEV;
	efi_file_protocol_t *root = NULL;
	status = filesystem->open_volume(filesystem, &root);
	if(EFI_ERROR(status) || !root || !root->open || !root->close)
		return -EIO;
	efi_file_protocol_t *file = NULL;
	status = root->open(root, &file, path,
		EFI_FILE_MODE_READ, 0);
	if(EFI_ERROR(status) || !file || !file->read || !file->get_info
			|| !file->close) {
		(void)root->close(root);
		return -ENOENT;
	}
	size_t expected_length = 0;
	int ret = efi_file_size(context, file, maximum_bytes, &expected_length);
	if(ret != 0) {
		(void)file->close(file);
		(void)root->close(root);
		return ret;
	}
	uint64_t page_count = math_roundup(expected_length, MEM_4K)
		>> MEM_4KSHIFT;
	void *buffer = NULL;
	status = context->boot_services->allocate_pages(EfiAllocateAnyPages,
		EfiLoaderData, page_count, &buffer);
	if(EFI_ERROR(status) || !buffer) {
		(void)file->close(file);
		(void)root->close(root);
		return -ENOMEM;
	}
	size_t length = 0;
	while(length < expected_length) {
		size_t chunk = expected_length - length;
		status = file->read(file, &chunk, (uint8_t *)buffer + length);
		if(EFI_ERROR(status) || chunk == 0 || chunk > expected_length - length)
			break;
		length += chunk;
	}
	uint8_t extra_byte;
	size_t extra_length = 1;
	efi_status_t extra_status = file->read(file, &extra_length, &extra_byte);
	size_t final_length = 0;
	ret = efi_file_size(context, file, maximum_bytes, &final_length);
	(void)file->close(file);
	(void)root->close(root);
	if(EFI_ERROR(status) || length != expected_length
			|| (extra_status != EFI_SUCCESS && extra_status != EFI_END_OF_FILE)
			|| extra_length != 0 || ret != 0 || final_length != expected_length) {
		(void)context->boot_services->free_pages(buffer, page_count);
		return -EINVAL;
	}
	*out_bytes = buffer;
	*out_length = length;
	*out_physical = (uintptr_t)buffer;
	*out_page_count = page_count;
	return 0;
}

/*
 * root bundle 的来源一：LoadFile2 + Linux initrd vendor 设备路径。
 * iPXE / GRUB 把 bundle 当 initrd 交进来（PXE 场景），boot_env 不需要网络代码。
 * 取不到返回 -ENODEV，由 efi_capture_root_bundle 回退 SFS。
 * BootPolicy 传 0：数据文件不是启动策略的一部分。
 */
static int efi_capture_load_file2(efi_boot_context_t *context, size_t maximum_bytes,
		const void **out_bytes, size_t *out_length, uintptr_t *out_physical,
		uint64_t *out_page_count) {
	if(!context || !context->boot_services) return -EINVAL;
	if(!context->boot_services->locate_device_path) return -ENODEV;
	struct {
		efi_device_path_vendor_t vendor;
		efi_device_path_header_t end;
	} path;
	memset(&path, 0, sizeof(path));
	path.vendor.header.type = EFI_DEVICE_PATH_TYPE_MEDIA;
	path.vendor.header.sub_type = EFI_DEVICE_PATH_SUBTYPE_MEDIA_VENDOR;
	path.vendor.header.length[0] = (uint8_t)sizeof(path.vendor);
	path.vendor.vendor_guid = (guid_t)LINUX_EFI_INITRD_MEDIA_GUID;
	path.end.type = EFI_DEVICE_PATH_TYPE_END;
	path.end.sub_type = EFI_DEVICE_PATH_SUBTYPE_END_ENTIRE;
	path.end.length[0] = (uint8_t)sizeof(path.end);
	efi_device_path_header_t *walk = (efi_device_path_header_t *)&path;
	efi_handle_t device = NULL;
	guid_t file2_guid = EFI_LOAD_FILE2_PROTOCOL_GUID;
	efi_status_t status = context->boot_services->locate_device_path(
			&file2_guid, (void **)&walk, &device);
	if(EFI_ERROR(status) || !device) return -ENODEV;
	efi_load_file2_protocol_t *file2 = NULL;
	status = context->boot_services->open_protocol(device, &file2_guid,
			(void **)&file2, context->image_handle, NULL,
			EFI_OPEN_PROTOCOL_GET_PROTOCOL);
	if(EFI_ERROR(status) || !file2 || !file2->load_file) return -ENODEV;
	size_t length = 0;
	status = file2->load_file(file2, walk, 0, &length, NULL);
	if(status != EFI_BUFFER_TOO_SMALL || length == 0 || length > maximum_bytes)
		return -EINVAL;
	uint64_t page_count = math_roundup(length, MEM_4K) >> MEM_4KSHIFT;
	void *buffer = NULL;
	status = context->boot_services->allocate_pages(EfiAllocateAnyPages,
			EfiLoaderData, page_count, &buffer);
	if(EFI_ERROR(status) || !buffer) return -ENOMEM;
	size_t actual = length;
	status = file2->load_file(file2, walk, 0, &actual, buffer);
	if(EFI_ERROR(status) || actual != length) {
		(void)context->boot_services->free_pages(buffer, page_count);
		return -EIO;
	}
	*out_bytes = buffer;
	*out_length = length;
	*out_physical = (uintptr_t)buffer;
	*out_page_count = page_count;
	return 0;
}

/* LoadFile2 优先（iPXE/GRUB initrd），SFS 兜底（USB/HDD/虚拟介质）。 */
static int efi_capture_root_bundle(efi_boot_context_t *context,
		const char16_t *sfs_path, size_t maximum_bytes, const void **out_bytes,
		size_t *out_length, uintptr_t *out_physical, uint64_t *out_page_count) {
	int ret = efi_capture_load_file2(context, maximum_bytes, out_bytes, out_length,
			out_physical, out_page_count);
	if(ret == 0) return 0;
	return efi_capture_fixed_file(context, sfs_path, maximum_bytes, out_bytes,
			out_length, out_physical, out_page_count);
}

#ifdef QEMU_INTEGRATION_TEST
static int efi_capture_boot_payload(efi_boot_context_t *context,
		const void **out_bytes, size_t *out_length, uintptr_t *out_physical,
		uint64_t *out_page_count) {
	return efi_capture_fixed_file(context, integration_manifest_path,
		BOOT_PAYLOAD_MAX_BYTES, out_bytes, out_length, out_physical,
		out_page_count);
}

static int efi_capture_integration_runtime_payload(
		efi_boot_context_t *context, const void **out_bytes,
		size_t *out_length, uintptr_t *out_physical,
		uint64_t *out_page_count) {
	return efi_capture_fixed_file(context, integration_runtime_payload_path,
		RUNTIME_PAYLOAD_MAX_BYTES, out_bytes, out_length, out_physical,
		out_page_count);
}
#endif
#endif

static int efi_find_rsdp(efi_boot_context_t *context,
		uintptr_t *out_physical) {
	if(!out_physical || !context->system_table->conf_tables)
		return -EINVAL;
	if(context->system_table->conf_table_nentries
		 > SIZE_MAX / sizeof(efi_configuration_table_t))
		return -EOVERFLOW;

	guid_t acpi_v1 = EFI_ACPI_1_TABLE_GUID;
	guid_t acpi_v2 = EFI_ACPI_2_TABLE_GUID;
	uintptr_t v1 = 0;
	uintptr_t v2 = 0;
	for(uint64_t i = 0; i < context->system_table->conf_table_nentries; ++i) {
		efi_configuration_table_t *entry = &context->system_table->conf_tables[i];
		if(memcmp(&entry->guid, &acpi_v1, sizeof(entry->guid)) == 0)
			v1 = (uintptr_t)entry->table;
		if(memcmp(&entry->guid, &acpi_v2, sizeof(entry->guid)) == 0)
			v2 = (uintptr_t)entry->table;
	}
	*out_physical = (v2 ? v2 : v1);
	return *out_physical ? 0 : -ENOENT;
}

static int efi_capture_rsdp(efi_boot_context_t *context,
												const void **out_bytes,
														uintptr_t *out_physical,
														size_t *out_length,
														uint64_t *out_page_count) {
	uintptr_t source_physical;
	int ret = efi_find_rsdp(context, &source_physical);
	if(ret != 0)
		return ret;
	const struct acpi_rsdp *source = (const struct acpi_rsdp *)source_physical;
	size_t source_length = 20;
	if(source->revision >= 2)
		source_length = source->length;
	if(source_length < 20 || source_length > sizeof(struct acpi_rsdp)
		 || acpi_validate_rsdp(source, source_length) != 0)
		return -EINVAL;

	void *copy = NULL;
	USING(context->boot_services->allocate_pages, allocate_pages);
	efi_status_t status =
			allocate_pages(EfiAllocateAnyPages, EfiLoaderData, 1, &copy);
	if(EFI_ERROR(status) || !copy)
		return -ENOMEM;
	memset(copy, 0, MEM_4K);
	memcpy(copy, source, source_length);
	*out_bytes = copy;
	*out_physical = (uintptr_t)copy;
	*out_length = source_length;
	*out_page_count = 1;
	return 0;
}

int efi_boot_env_begin(efi_handle_t image_handle,
								 efi_system_table_t *system_table,
								 uintptr_t linker_image_start,
								 uintptr_t linker_image_end) {
	efi_boot_context_t context;
	int ret = efi_context_init(&context, image_handle, system_table);
	if(ret != 0) return ret;
	efi_loaded_image_protocol_t *loaded_image = context.loaded_image;
	if(!loaded_image || linker_image_start >= linker_image_end
		 || loaded_image->image_base != (void *)linker_image_start
		 || loaded_image->image_size < linker_image_end - linker_image_start)
		return -EINVAL;
	if(loaded_image->image_size > UINTPTR_MAX - linker_image_start)
		return -EOVERFLOW;
	uintptr_t image_end = linker_image_start + loaded_image->image_size;
	if(image_end > (1ULL << g_machine_conf.physical_address_bits))
		return -ERANGE;
	uintptr_t image_page_start = linker_image_start & ~MEM_4KMASK;
	uintptr_t image_page_end = math_roundup(image_end, MEM_4K);
	if(image_page_end < image_end)
		return -EOVERFLOW;
	ret = efi_validate_bootstrap_prerequisites();
	if(ret != 0)
		return ret;

	const char *command_line = NULL;
	size_t command_line_length = 0;
	uintptr_t command_line_physical = 0;
	uint64_t command_line_page_count = 0;
	const void *boot_payload = NULL;
	size_t boot_payload_length = 0;
	uintptr_t boot_payload_physical = 0;
	uint64_t boot_payload_page_count = 0;
	const void *runtime_payload = NULL;
	size_t runtime_payload_length = 0;
	uintptr_t runtime_payload_physical = 0;
	uint64_t runtime_payload_page_count = 0;
	const void *rsdp = NULL;
	uintptr_t rsdp_physical = 0;
	size_t rsdp_length = 0;
	uint64_t rsdp_page_count = 0;
	ret = efi_capture_command_line(&context,
																 &command_line,
																 &command_line_length,
																 &command_line_physical,
																 &command_line_page_count);
	if(ret != 0) goto fail;

#ifdef QEMU_INTEGRATION_TEST
	ret = efi_capture_boot_payload(&context, &boot_payload,
		&boot_payload_length, &boot_payload_physical, &boot_payload_page_count);
	if(ret != 0) goto fail;
	ret = efi_capture_integration_runtime_payload(&context, &runtime_payload,
		&runtime_payload_length, &runtime_payload_physical,
		&runtime_payload_page_count);
	if(ret != 0) goto fail;
#endif
#if defined(VTD_DENY_ALL_ACTIVATION) && !defined(QEMU_INTEGRATION_TEST)
	ret = efi_capture_root_bundle(&context, production_root_bundle_path,
		ROOT_BUNDLE_MAX_BYTES, &runtime_payload, &runtime_payload_length,
		&runtime_payload_physical, &runtime_payload_page_count);
	if(ret != 0) goto fail;
#endif

	ret = efi_capture_rsdp(&context, &rsdp, &rsdp_physical, &rsdp_length,
		&rsdp_page_count);
	if(ret != 0) goto fail;
	ret = efi_allocate_final_map_buffer(&context);
	if(ret != 0) goto fail;
	ret = efi_audit_preliminary_memory_map(&context);
	if(ret != 0) goto fail;

	boot_env_begin_input_t input = {
			.kernel_image_start = image_page_start,
			.kernel_image_page_count =
					(image_page_end - image_page_start) >> MEM_4KSHIFT,
			.command_line = command_line,
			.command_line_length = command_line_length,
			.command_line_physical = command_line_physical,
			.command_line_page_count = command_line_page_count,
			.boot_payload = boot_payload,
			.boot_payload_length = boot_payload_length,
			.boot_payload_physical = boot_payload_physical,
			.boot_payload_page_count = boot_payload_page_count,
			.runtime_payload = runtime_payload,
			.runtime_payload_length = runtime_payload_length,
			.runtime_payload_physical = runtime_payload_physical,
			.runtime_payload_page_count = runtime_payload_page_count,
			.firmware_table_kind = BOOT_FIRMWARE_TABLE_ACPI_RSDP,
			.firmware_table = rsdp,
			.firmware_table_physical = rsdp_physical,
			.firmware_table_length = rsdp_length,
			.firmware_table_page_count = rsdp_page_count,
			.final_memory_map_physical = (uintptr_t)context.final_map_buffer,
			.final_memory_map_page_count = context.final_map_page_count,
			.requirements =
					{
							.required_provider_milestones =
									X86_UEFI_MANDATORY_PROVIDER_MILESTONES,
							.required_architecture_prerequisites =
									X86_UEFI_MANDATORY_ARCH_PREREQUISITES,
							.hard_required_handoffs = X86_UEFI_MANDATORY_HANDOFFS,
					},
			.provider_capabilities = X86_UEFI_MANDATORY_PROVIDER_MILESTONES,
			.architecture_prerequisites = X86_UEFI_MANDATORY_ARCH_PREREQUISITES,
			.architecture_prerequisite_mask =
					X86_BOOT_ENV_ARCH_PREREQUISITE_MASK,
			.provider_ops = &efi_provider_ops,
			.provider_private = &context,
			.provider_private_size = sizeof(context),
			.page_allocator_ops = &efi_page_allocator,
	};
	ret = boot_env_begin(&input);
	if(ret == 0) return 0;

fail:
	if(context.final_map_buffer && context.final_map_page_count)
		(void)context.boot_services->free_pages(context.final_map_buffer,
			context.final_map_page_count);
	if(rsdp && rsdp_page_count)
		(void)context.boot_services->free_pages((void *)rsdp, rsdp_page_count);
	if(runtime_payload && runtime_payload_page_count)
		(void)context.boot_services->free_pages((void *)runtime_payload,
			runtime_payload_page_count);
	if(boot_payload && boot_payload_page_count)
		(void)context.boot_services->free_pages((void *)boot_payload,
			boot_payload_page_count);
	if(command_line && command_line_page_count)
		(void)context.boot_services->free_pages((void *)command_line,
			command_line_page_count);
	return ret;
}

static int efi_boot_env_exit(efi_boot_context_t *context,
		efi_boot_memory_snapshot_t *out_snapshot) {
	if(!context || !out_snapshot)
		return -EINVAL;
	efi_boot_services_t *boot_services = context->boot_services;
	efi_runtime_services_t *runtime_services = context->runtime_services;
	USING(boot_services->get_memory_map, get_memory_map);
	USING(boot_services->exit_boot_services, exit_boot_services);
	USING(runtime_services->set_virtual_address_map, set_virtual_address_map);

	size_t map_size = 0;
	uint64_t map_key = 0;
	size_t descriptor_size = 0;
	uint32_t descriptor_version = 0;
	efi_status_t status = get_memory_map(&map_size,
																			 NULL,
																			 &map_key,
																			 &descriptor_size,
																			 &descriptor_version);
	if(status != EFI_BUFFER_TOO_SMALL || map_size == 0
		 || descriptor_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
		 || map_size > EFI_MEMORY_MAP_MAX_SIZE)
		return -EINVAL;

	size_t capacity = context->final_map_capacity;
	efi_memory_descriptor_t *map = context->final_map_buffer;
	if(!map || capacity == 0)
		return -EINVAL;
	int ret = boot_env_seal_allocations();
	if(ret != 0)
		return ret;

	bool exited = false;
	for(uint32_t attempt = 0; attempt < EFI_MEMORY_MAP_MAX_RETRIES; ++attempt) {
		map_size = capacity;
		status = get_memory_map(&map_size,
														map,
														&map_key,
														&descriptor_size,
														&descriptor_version);
		if(status == EFI_BUFFER_TOO_SMALL)
			return -E2BIG;
		if(status != EFI_SUCCESS || descriptor_size == 0 || map_size == 0
			 || map_size > capacity || map_size % descriptor_size != 0)
			return -EINVAL;
		status = exit_boot_services(context->image_handle, map_key);
		if(status == EFI_SUCCESS) {
			exited = true;
			break;
		}
		if(status != EFI_INVALID_PARAMETER)
			return -EIO;
	}
	if(!exited)
		return -EAGAIN;
	ret = boot_env_provider_milestone_complete(
			BOOT_ENV_MILESTONE_FINAL_MAP_CAPTURED
			| BOOT_ENV_MILESTONE_FIRMWARE_EXITED);
	if(ret != 0)
		return ret;

	size_t entry_count = map_size / descriptor_size;
	size_t bad_index;
	ret = efi_boot_runtime_map_prepare(map,
																		 descriptor_size,
																		 entry_count,
																		 g_machine_conf.physical_address_bits,
																		 g_direct_map_phys_limit,
																		 &bad_index);
	if(ret != 0)
		return ret;
	status = set_virtual_address_map(map_size,
																	 descriptor_size,
																	 descriptor_version,
																	 map);
	if(status != EFI_SUCCESS)
		return -EIO;
	ret = boot_env_provider_milestone_complete(
			BOOT_ENV_MILESTONE_RUNTIME_MAP_COMMITTED);
	if(ret != 0)
		return ret;

	sort(map, entry_count, descriptor_size, false, efi_memory_map_cmp_gt);
	ret = efi_boot_memory_map_validate(map,
																		 descriptor_size,
																		 entry_count,
																		 g_machine_conf.physical_address_bits,
																		 &bad_index);
	if(ret != 0)
		return ret;

	*out_snapshot = (efi_boot_memory_snapshot_t){
			.map = map,
			.map_size = map_size,
			.descriptor_size = descriptor_size,
			.entry_count = entry_count,
			.descriptor_version = descriptor_version,
	};
	return 0;
}

static int efi_provider_prepare_memory(void *provider_private) {
	efi_boot_context_t *context = provider_private;
	if(context->memory_snapshot.map)
		return -EALREADY;
	return efi_boot_env_exit(context, &context->memory_snapshot);
}

static boot_memory_entry_t
efi_translate_memory_entry(const efi_memory_descriptor_t *descriptor) {
	boot_memory_entry_t entry = {
			.physical_start = descriptor->physical_start,
			.page_count = descriptor->number_of_pages,
			.kind = BOOT_MEMORY_UNKNOWN,
			.owner = BOOT_MEMORY_OWNER_FIRMWARE,
	};
	if(efi_memory_is_manageable(descriptor->type)) {
		entry.kind = BOOT_MEMORY_RAM;
		entry.owner = BOOT_MEMORY_OWNER_NONE;
		entry.attributes |= BOOT_MEMORY_MANAGEABLE;
	} else if(descriptor->type == EfiACPIReclaimMemory
						|| descriptor->type == EfiACPIMemoryNVS) {
		entry.kind = BOOT_MEMORY_RAM;
		entry.owner = BOOT_MEMORY_OWNER_PLATFORM;
		entry.firmware_class = descriptor->type == EfiACPIReclaimMemory
			? BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM
			: BOOT_MEMORY_FIRMWARE_ACPI_NVS;
	} else if(descriptor->type == EfiMemoryMappedIO) {
		entry.kind = BOOT_MEMORY_MMIO;
	} else if(descriptor->type == EfiMemoryMappedIOPortSpace) {
		entry.kind = BOOT_MEMORY_IO_PORT;
	} else if(descriptor->type == EfiRuntimeServicesCode
			|| descriptor->type == EfiRuntimeServicesData) {
		entry.firmware_class = BOOT_MEMORY_FIRMWARE_RUNTIME_SERVICES;
	} else if(descriptor->type == EfiReservedMemoryType) {
		entry.firmware_class = BOOT_MEMORY_FIRMWARE_RESERVED;
	} else if(descriptor->type == EfiPersistentMemory) {
		entry.kind = BOOT_MEMORY_PERSISTENT;
	}
	if(descriptor->attribute & EFI_MEMORY_RUNTIME)
		entry.attributes |= BOOT_MEMORY_RUNTIME;
	return entry;
}

static int efi_provider_for_each_memory(void *provider_private,
																				boot_memory_entry_callback_t callback,
																				void *callback_private) {
	efi_boot_context_t *context = provider_private;
	efi_boot_memory_snapshot_t *snapshot = &context->memory_snapshot;
	if(!snapshot->map || !callback)
		return -EINVAL;
	for(size_t i = 0; i < snapshot->entry_count; ++i) {
		efi_memory_descriptor_t descriptor = {0};
		memcpy(&descriptor,
				 (const uint8_t *)snapshot->map
						 + i * snapshot->descriptor_size,
					 EFI_MEMORY_DESCRIPTOR_MIN_SIZE);
		boot_memory_entry_t entry = efi_translate_memory_entry(&descriptor);
		int ret = callback(callback_private, &entry);
		if(ret != 0)
			return ret;
	}
	return 0;
}
