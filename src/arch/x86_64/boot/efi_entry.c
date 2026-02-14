#include <efi/efi.h>

#include <boot/cmdline.h>

#include <mm/vmem.h>

#include <drv/serial.h>

#include <utils/lock.h>
#include <utils/memutils.h>
#include <utils/debug.h>
#include <utils/string.h>

#include <elf.h>

static uint16_t __attribute__((section(".reloc"), used)) __relocTable[5] = {
		0, 0, 0xa, 0, 0};

static efi_system_table_t *efi_system_table = NULL;
static efi_handle_t efi_image_handle = NULL;
static spinlock_t efi_system_table_lock = {0};
static efi_main_framebuffer_t efi_main_framebuffer = {0};

extern list_node_t __global_list_heads_begin, __global_list_heads_end;
extern status_t kernel_main();

static void relocate_kernel() {
	uintptr_t image_base = 0;
	Elf64_Rela *rela = NULL;

	__asm__ volatile("leaq __image_base(%%rip), %0" : "=r"(image_base));
	__asm__ volatile("leaq _rela(%%rip), %0" : "=r"(rela));

	for(uint32_t i = 0; ELF64_R_TYPE(rela[i].r_info) != R_X86_64_NONE; ++i) {
		if(ELF64_R_TYPE(rela[i].r_info) != R_X86_64_RELATIVE) continue;

		*(uintptr_t *)(image_base + rela[i].r_offset) += image_base;
	}
}

static void init_global_list_heads() {
	size_t n = &__global_list_heads_end - &__global_list_heads_begin;
	list_node_t *p = &__global_list_heads_begin;

	for(size_t i = 0; i < n; ++i) list_init(&p[i]);
}

static void *relocate_service_table(efi_table_header_t *header) {
	uintptr_t *p =
			(uintptr_t *)(((uintptr_t)header) + sizeof(efi_table_header_t));
	int nptrs =
			(header->table_size - sizeof(efi_table_header_t)) / sizeof(void *);

	for(int i = 0; i < nptrs; ++i) *p = vmem_higher_half_ptr(*p);

	return (void *)vmem_higher_half_ptr(header);
}

static void init_main_efifb() {
	efi_boot_services_t *bs = efi_system_table->boot_services;
	efi_graphics_output_protocol_t *gop = NULL;
	guid_t gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
	efi_gop_mode_info_t *info = NULL;

	bs->locate_protocol(&gop_guid, NULL, (void **)&gop);
	if(!gop) return;

	const char *p = boot_cmdline_get_value_pos("efifb");
	if(p && *p == '=') {
		++p;
		if(memcmp(p, "max_res", 7) == 0) {
			size_t size = 0;
			uint64_t max_pixel_count = 0;
			int max_index = 0;
			for(unsigned i = 0; i < gop->current_mode->max_mode_index; ++i) {
				gop->query_mode(gop, i, &size, &info);

				uint64_t pixel_count = info->width * info->height;
				if(pixel_count > max_pixel_count) {
					max_pixel_count = pixel_count;
					max_index = i;
				}
			}

			gop->set_mode(gop, max_index);
		} else if(memcmp(p, "mode@", 5) == 0) {
			p += 5;

			int64_t width = atoll(&p);
			if(*p != 'x') goto invalid;
			++p;
			int64_t height = atoll(&p);
			if(width <= 0 || height <= 0) goto invalid;

			size_t size = 0;
			unsigned i;

			for(i = 0; i < gop->current_mode->max_mode_index; ++i) {
				gop->query_mode(gop, i, &size, &info);

				debug_msg("efifb: mode[%d] %dx%d", i, info->width, info->height);

				if(info->width == width && info->height == height) {
					gop->set_mode(gop, i);
					break;
				}
			}

			if(i == gop->current_mode->max_mode_index)
				serial_printf("efifb: unable to switch to mode %ldx%ld\n", width,
											height);
		} else {
		invalid:
			serial_printf("efifb: ignored unrecognized option\n");
		}
	}

	info = gop->current_mode->info;

	if(info->pixel_format > EfiPixelRGB) return;

	efi_main_framebuffer.flags =
			EFI_MAIN_FB_AVAILABLE
			| (EFI_MAIN_FB_BGR * !!(info->pixel_format == EfiPixelBGR));
	efi_main_framebuffer.width = info->width;
	efi_main_framebuffer.actual_width = info->actual_width;
	efi_main_framebuffer.height = info->height;
	efi_main_framebuffer.framebuffer_base =
			vmem_higher_half(gop->current_mode->framebuffer_base);
}

EFIAPI
efi_status_t kernel_entry(efi_handle_t image_handle,
													efi_system_table_t *system_table) {
	relocate_kernel();
	init_global_list_heads();

	serial_init(0x3f8, 9600);

	//	重定向system_table中的一些指针
	efi_system_table = vmem_higher_half_ptr(system_table);
	efi_image_handle = image_handle;	//	这个不能重定向

	efi_system_table->boot_services =
			(efi_boot_services_t *)relocate_service_table(
					&efi_system_table->boot_services->header);
	efi_system_table->runtime_services =
			(efi_runtime_services_t *)relocate_service_table(
					&efi_system_table->runtime_services->header);

	int ntables = efi_system_table->number_of_configuration_table;
	efi_system_table->configuration_tables =
			vmem_higher_half_ptr(efi_system_table->configuration_tables);
	for(int i = 0; i < ntables; ++i)
		efi_system_table->configuration_tables[i].table =
				vmem_higher_half_ptr(efi_system_table->configuration_tables[i].table);

	//	将load_options转换为ascii字符串并存放在EFI_ASCII_LOAD_OPTION_ADDR
	//	我们不打算在启动参数支持unicode 检测到非ascii字符我们就不干了(
	efi_loaded_image_protocol_t *lip = NULL;
	guid_t lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;

	efi_status_t status = efi_system_table->boot_services->open_protocol(
			efi_image_handle, &lip_guid, (void **)&lip, NULL, NULL,
			EFI_OPEN_PROTOCOL_GET_PROTOCOL);

	// __early_panic(efi_system_table->boot_services->open_protocol, lip);
	if(status || !lip) return EFI_ABORTED;

	int load_options_len = lip->load_options_size / sizeof(uint16_t);
	if(load_options_len > EFI_ASCII_LOAD_OPTION_MAX_SIZE - 1) return EFI_ABORTED;

	uint16_t *utf16 = (uint16_t *)lip->load_options;
	char *ascii = (char *)EFI_ASCII_LOAD_OPTION_ADDR;
	for(int i = 0; i < load_options_len; ++i) {
		uint16_t c = utf16[i];
		if(c > INT8_MAX) return EFI_ABORTED;
		ascii[i] = (char)c;
	}

	ascii[load_options_len] = 0;

	init_main_efifb();

	return kernel_main();
}

efi_system_table_t *efi_acquire_system_table() {
	spinlock_acquire(&efi_system_table_lock);

	return efi_system_table;
}

void efi_release_system_table(efi_system_table_t __maybe_unused *system_table) {
	assert(system_table == efi_system_table);

	spinlock_release(&efi_system_table_lock);
}

efi_handle_t efi_get_image_handle() {
	return efi_image_handle;
}

efi_main_framebuffer_t *efi_get_main_framebuffer() {
	return &efi_main_framebuffer;
}