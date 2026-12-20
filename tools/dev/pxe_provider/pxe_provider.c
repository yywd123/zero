/*
 * PXE 场景的替身 provider（开发/测试专用，不进 production 产物）。
 *
 * 为什么需要它：库存 iPXE ROM 只把 DHCP 指定的一个文件加载起来，不会给被启动镜像
 * 传 initrd。真实 PXE 里这一步由 GRUB / iPXE 完成——它们把 initrd 暴露成 LoadFile2
 * 协议。这个程序做同一件事：读 ROOT.BND，在 Linux initrd vendor 设备路径上安装
 * LoadFile2，再 LoadImage + StartImage zero.efi，于是 zero.efi 走的是真实的 File2
 * 取字节路径，而不是 SFS 兜底。
 *
 * ESP 布局：
 *   \EFI\BOOT\BOOTX64.EFI   本程序
 *   \ZERO.EFI               被启动的内核镜像
 *   \ROOT.BND               要交给它的 bundle
 *
 * 两个必须知道的约束（都踩过）：
 *   1. objcopy 把 ELF 转 efi-app 时不生成可用的 PE .reloc。静态初始化器里存的函数
 *      地址会原样留在映像里（是段内偏移，不是运行地址）。所以协议结构体的函数指针
 *      必须在运行期赋值，见 efi_main 里的 file2.load_file = serve_bundle。
 *   2. 装着 LoadFile2 的句柄必须同时带 EFI_DEVICE_PATH_PROTOCOL，否则调用方的
 *      locate_device_path() 找不到它。
 */
#include <efi/initrd_path.h>
#include <efi/load_file2.h>
#include <efi/protocols.h>

#ifdef PXE_PROVIDER_DEBUG
static inline void probe(char c) {
	__asm__ volatile("outb %0, %1" : : "a"(c), "Nd"((uint16_t)0x3f8));
}
#else
static inline void probe(char c) { (void)c; }
#endif

static efi_boot_services_t *boot_services;

static void *bundle_bytes;
static size_t bundle_length;

static efi_status_t EFIAPI serve_bundle(efi_load_file2_protocol_t *this,
		efi_device_path_header_t *file_path, uint8_t boot_policy,
		size_t *buffer_size, void *buffer) {
	(void)this;
	(void)file_path;
	(void)boot_policy;
	if(!buffer_size) return __EFI_MAKE_ERR(2); /* EFI_INVALID_PARAMETER */
	if(!buffer) {
		*buffer_size = bundle_length;
		return EFI_BUFFER_TOO_SMALL;
	}
	if(*buffer_size < bundle_length) return EFI_BUFFER_TOO_SMALL;
	for(size_t i = 0; i < bundle_length; i++)
		((uint8_t *)buffer)[i] = ((const uint8_t *)bundle_bytes)[i];
	*buffer_size = bundle_length;
	return EFI_SUCCESS;
}

static size_t ascii_to_utf16(const char *text, char16_t *out, size_t capacity) {
	size_t n = 0;
	while(text[n]) {
		if(n + 1 >= capacity) break;
		out[n] = (char16_t)(uint8_t)text[n];
		n++;
	}
	if(n < capacity) out[n++] = 0;
	return n;
}

static int read_file_on(efi_handle_t device, const char16_t *path, size_t maximum,
		void **out_bytes, size_t *out_length) {
	guid_t fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
	efi_simple_file_system_protocol_t *filesystem = NULL;
	efi_status_t status = boot_services->open_protocol(device, &fs_guid,
			(void **)&filesystem, NULL, NULL, EFI_OPEN_PROTOCOL_GET_PROTOCOL);
	probe('a');
	if(EFI_ERROR(status) || !filesystem || !filesystem->open_volume) return -1;
	efi_file_protocol_t *root = NULL;
	status = filesystem->open_volume(filesystem, &root);
	if(EFI_ERROR(status) || !root) return -2;
	probe('b');
	efi_file_protocol_t *file = NULL;
	status = root->open(root, &file, path, EFI_FILE_MODE_READ, 0);
	probe('c');
	if(EFI_ERROR(status) || !file) {
		(void)root->close(root);
		return -3;
	}
	uint8_t *buffer = NULL;
	status = boot_services->allocate_pool(EfiLoaderData, maximum, (void **)&buffer);
	if(EFI_ERROR(status) || !buffer) {
		(void)file->close(file);
		(void)root->close(root);
		return -4;
	}
	size_t total = 0;
	for(;;) {
		if(total >= maximum) {
			(void)file->close(file);
			(void)root->close(root);
			return -5;
		}
		size_t chunk = maximum - total;
		status = file->read(file, &chunk, buffer + total);
		if(EFI_ERROR(status)) {
			(void)file->close(file);
			(void)root->close(root);
			return -6;
		}
		if(chunk == 0) break;
		total += chunk;
	}
	(void)file->close(file);
	(void)root->close(root);
	probe('d');
	if(total == 0) return -7;
	*out_bytes = buffer;
	*out_length = total;
	return 0;
}

efi_status_t EFIAPI efi_main(efi_handle_t image_handle,
		efi_system_table_t *table) {
	probe('P');
	boot_services = table->boot_services;

	guid_t image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
	efi_loaded_image_protocol_t *image = NULL;
	efi_status_t status = boot_services->open_protocol(image_handle, &image_guid,
			(void **)&image, image_handle, NULL, EFI_OPEN_PROTOCOL_GET_PROTOCOL);
	if(EFI_ERROR(status) || !image) return __EFI_MAKE_ERR(1);

	char16_t bundle_path[24];
	char16_t kernel_path[24];
	ascii_to_utf16("\\ROOT.BND", bundle_path, sizeof(bundle_path) / sizeof(bundle_path[0]));
	ascii_to_utf16("\\ZERO.EFI", kernel_path, sizeof(kernel_path) / sizeof(kernel_path[0]));

	void *kernel_bytes = NULL;
	size_t kernel_length = 0;
	if(read_file_on(image->device_handle, bundle_path, 4 * 1024 * 1024,
			&bundle_bytes, &bundle_length) != 0) {
		/* 缺 bundle 也继续启动内核：由它自己的 boot env 报告取不到 bundle。 */
		bundle_bytes = NULL;
		bundle_length = 0;
	}
	if(read_file_on(image->device_handle, kernel_path, 32 * 1024 * 1024,
			&kernel_bytes, &kernel_length) != 0)
		return __EFI_MAKE_ERR(4);

	uint8_t path[sizeof(efi_device_path_vendor_t) + sizeof(efi_device_path_header_t)];
	static efi_load_file2_protocol_t file2;
	guid_t path_guid = EFI_DEVICE_PATH_PROTOCOL_GUID;
	guid_t file2_guid = EFI_LOAD_FILE2_PROTOCOL_GUID;
	efi_handle_t provider_handle = NULL;
	if(bundle_bytes) {
		if(efi_initrd_media_path(path, sizeof(path)) != sizeof(path))
			return __EFI_MAKE_ERR(5);
		file2.load_file = serve_bundle; /* 运行期赋值，理由见文件头注释 */
		probe('5');
		status = boot_services->install_protocol_interface(
				&provider_handle, &path_guid, 0 /* EFI_NATIVE_INTERFACE */, path);
		if(EFI_ERROR(status)) return __EFI_MAKE_ERR(6);
		probe('6');
		status = boot_services->install_protocol_interface(&provider_handle, &file2_guid,
				0, &file2);
		if(EFI_ERROR(status)) return __EFI_MAKE_ERR(7);
		probe('7');
	}

	efi_handle_t kernel_handle = NULL;
	status = boot_services->load_image(0, image_handle, NULL, kernel_bytes,
			kernel_length, &kernel_handle);
	if(EFI_ERROR(status) || !kernel_handle) return __EFI_MAKE_ERR(8);
	probe('8');
	size_t exit_data_size = 0;
	char16_t *exit_data = NULL;
	return boot_services->start_image(kernel_handle, &exit_data_size, &exit_data);
}
