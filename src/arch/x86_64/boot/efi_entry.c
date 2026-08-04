/*
 * UEFI 启动入口
 *
 * 职责: 从 UEFI 固件接收控制权,完成 ELF 动态重定位（relocate_kernel）、
 *       读取加载选项（load_cmdline）、拒绝 LA57 固件模式并探测 PDPE1GB、
 *       构建早期 higher-half 页表,最后跳转到高半地址继续执行 kernel_main
 *
 * 启动流程:
 *   1. kernel_entry()       UEFI → 内核入口完成重定位和特性探测
 *   2. pagetable_prepare()  构建覆盖所有物理内存的 early 页表
 *   3. bootstrap_higher_half()  加载新页表并通过长跳转进入 higher half
 *   4. higher_half_trampoline() 在 higher half 重新重定位,初始化链表头,调用
 * kernel_main()
 *
 * 关键约束: 在调用 ExitBootServices() 之前（在 pmem_init() 中完成）,
 *           只能使用 UEFI 提供的 AllocatePages/AllocatePool 分配内存
 *
 * 详见 doc/learning/boot-flow.md
 */
#include <efi/efi.h>

#include <kernel/paging.h>
#include <kernel/stage_hook.h>
#include <kernel/io.h>
#include <kernel/cpu.h>
#include <kernel/cache.h>

#include <mm/vmem.h>

#include <drv/early_serial.h>
#include <drv/hpet.h>
#include <drv/pc_speaker.h>

#include <stddef.h>
#include <stdint.h>
#include <utils/boot_cmdline.h>
#include <utils/math_helper.h>
#include <utils/encoding.h>
#include <utils/lock.h>
#include <utils/debug.h>

#include <third-party/musl/elf.h>

extern list_node_t __global_list_heads_begin[];
extern list_node_t __global_list_heads_end[];

efi_system_table_t *g_efi_system_table = NULL;
efi_handle_t g_efi_image_handle = NULL;

static efi_loaded_image_protocol_t *loaded_image_protocol = NULL;

uintptr_t efi_pointer_to_physical(const void *pointer) {
	uintptr_t address = (uintptr_t)pointer;
	if((address & g_machine_conf.vmem_higher_half_mask)
		 == g_machine_conf.vmem_higher_half_mask)
		return vmem_strip_mask(address);
	return address;
}

static void init_global_list_heads() {
	size_t nr = __global_list_heads_end - __global_list_heads_begin;

	for(size_t i = 0; i < nr; ++i)
		list_init(&__global_list_heads_begin[i]);
}


#define BOOT_LOAD_OPTIONS_MAX_BYTES (64 * 1024)

static bool
efi_validate_table(const void *table, uint64_t signature, size_t min_size) {
	if(!table)
		return false;

	efi_table_header_t *header = (efi_table_header_t *)table;
	if(header->signature != signature)
		return false;
	if(header->table_size < min_size)
		return false;

	return true;
}

static void efi_capture_runtime_env(efi_handle_t image_handle,
																		efi_system_table_t *system_table) {
	if(!image_handle)
		panic("efi_capture_runtime_env: null image handle");
	if(!efi_validate_table(system_table,
												 EFI_SYSTEM_TABLE_SIGNATURE,
												 sizeof(efi_system_table_t)))
		panic("efi_capture_runtime_env: invalid system table");
	if(!efi_validate_table(system_table->boot_services,
												 EFI_BOOT_SERVICES_SIGNATURE,
												 sizeof(efi_boot_services_t)))
		panic("efi_capture_runtime_env: invalid boot services table");
	if(!efi_validate_table(system_table->runtime_services,
												 EFI_RUNTIME_SERVICES_SIGNATURE,
												 sizeof(efi_runtime_services_t)))
		panic("efi_capture_runtime_env: invalid runtime services table");

	g_efi_image_handle = image_handle;
	g_efi_system_table = system_table;
}

static void efi_load_protocols() {
	efi_status_t status = EFI_SUCCESS;

	USING(g_efi_system_table->boot_services->open_protocol, open_protocol);

	guid_t lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
	status = open_protocol(g_efi_image_handle,
												 &lip_guid,
												 (void **)&loaded_image_protocol,
												 NULL,
												 NULL,
												 EFI_OPEN_PROTOCOL_GET_PROTOCOL);

	if(EFI_ERROR(status) || !loaded_image_protocol)
		panic("efi_load_protocols: unable to load EFI_LOADED_IMAGE_PROTOCOL");
}

static char *load_cmdline() {
	USING(g_efi_system_table->boot_services->allocate_pages, allocate_pages);
	USING(loaded_image_protocol, lip);

	if(lip->load_options_size == 0 || !lip->load_options
		 || (lip->load_options_size % sizeof(uint16_t)) != 0)
		return "";

	int load_options_len = lip->load_options_size / sizeof(uint16_t);
	uint16_t *utf16 = (uint16_t *)lip->load_options;

	int decoded_len =
			encoding_ucs2_to_utf8(utf16, load_options_len, NULL, INT32_MAX);
	if(decoded_len < 0)
		panic("load_cmdline: invalid UTF-16 in load_options");
	if(decoded_len > BOOT_LOAD_OPTIONS_MAX_BYTES)
		panic("load_cmdline: load_options exceeds size limit(%d bytes)",
					BOOT_LOAD_OPTIONS_MAX_BYTES);

	uint64_t output_len = (uint64_t)decoded_len + 1;
	uint64_t nr_pages = math_roundup(output_len, MEM_4K) >> MEM_4KSHIFT;
	char *buf = NULL;
	efi_status_t status = allocate_pages(EfiAllocateAnyPages,
																			 EfiLoaderData,
																			 nr_pages,
																			 (void **)&buf);
	if(status)
		panic("load_cmdline: AllocatePages failed");

	int out_len = encoding_ucs2_to_utf8(utf16, load_options_len, buf, output_len);
	if(out_len != decoded_len)
		panic("load_cmdline: inconsistent load_option length");
	buf[out_len] = 0;

	return buf;
}

static void relocate_kernel(Elf64_Dyn *dynamic_begin,
														Elf64_Dyn *dynamic_end,
														uintptr_t source_base,
														uintptr_t source_end,
														uintptr_t destination_base) {
	uint64_t total_size = 0;
	uint64_t entry_size = 0;
	uint64_t rela_offset = 0;
	bool found_null = false;
	bool found_rela = false;
	if(!dynamic_begin || !dynamic_end || dynamic_begin >= dynamic_end
		 || source_base >= source_end || (uintptr_t)dynamic_begin < source_base
		 || (uintptr_t)dynamic_end > source_end
		 || ((uintptr_t)dynamic_end - (uintptr_t)dynamic_begin) % sizeof(Elf64_Dyn)
						!= 0)
		panic("relocate: invalid image or dynamic bounds");
	for(Elf64_Dyn *p = dynamic_begin; p < dynamic_end; ++p) {
		if(p->d_tag == DT_NULL) {
			found_null = true;
			break;
		}
		if(p->d_tag == DT_RELA) {
			if(found_rela && rela_offset != p->d_un.d_ptr)
				panic("relocate: conflicting DT_RELA entries");
			rela_offset = p->d_un.d_ptr;
			found_rela = true;
		}

		if(p->d_tag == DT_RELASZ)
			total_size = p->d_un.d_val;
		if(p->d_tag == DT_RELAENT)
			entry_size = p->d_un.d_val;
	}
	if(!found_null)
		panic("relocate: dynamic table has no DT_NULL");

	if(total_size == 0) {
		if(found_rela || entry_size != 0)
			panic("relocate: inconsistent empty RELA metadata");
		return;
	}
	if(!found_rela || entry_size != sizeof(Elf64_Rela)
		 || total_size % entry_size != 0)
		panic("relocate: malformed RELA metadata size=%lu entry=%lu",
					total_size,
					entry_size);

	if(rela_offset > source_end - source_base
		 || total_size > source_end - source_base - rela_offset)
		panic("relocate: RELA table is outside loaded image");
	Elf64_Rela *rela = (Elf64_Rela *)(source_base + rela_offset);
	uint64_t count = total_size / entry_size;
	for(uint64_t i = 0; i < count; i++, rela++) {
		uint32_t type = ELF64_R_TYPE(rela->r_info);
		if(type == R_X86_64_NONE)
			continue;
		if(type != R_X86_64_RELATIVE)
			panic("relocate: unsupported relocation type %u", type);
		if(rela->r_offset > source_end - source_base
			 || sizeof(uintptr_t) > source_end - source_base - rela->r_offset
			 || rela->r_offset > UINTPTR_MAX - destination_base)
			panic("relocate: destination is outside loaded image");
		uintptr_t value;
		if(rela->r_addend >= 0) {
			if((uint64_t)rela->r_addend > UINTPTR_MAX - destination_base)
				panic("relocate: positive addend overflow");
			value = destination_base + (uintptr_t)rela->r_addend;
		} else {
			uint64_t magnitude = (uint64_t)(-(rela->r_addend + 1)) + 1;
			if(magnitude > destination_base)
				panic("relocate: negative addend underflow");
			value = destination_base - magnitude;
		}
		*(uintptr_t *)(destination_base + rela->r_offset) = value;
	}
}

void probe_machine_features() {
	uint64_t cr4;
	uint32_t eax, ebx, ecx, edx;
	uintptr_t vmem_higher_half_mask = 0xffff800000000000;
	asm volatile("mov %%cr4, %0" : "=r"(cr4));
	if(cr4 & CR4_LA57) {
		panic(
				"Zero supports only four-level paging; LA57 firmware mode unsupported");
	}
	cpu_validate_required_features();
	g_machine_conf.vmem_higher_half_mask = vmem_higher_half_mask;
	x86_cache_cpuid_snapshot_t cache_snapshot = {
			.max_basic_leaf = io_cpuid_max(CPUID_LEAF_BASIC_MAX),
	};
	io_cpuid(CPUID_LEAF_FEATURES, &eax, &ebx, &ecx, &edx);
	cache_snapshot.leaf1_ebx = ebx;
	cache_snapshot.leaf1_edx = edx;
	if(cache_snapshot.max_basic_leaf >= CPUID_LEAF_EXTENDED_FEATURES)
		io_cpuid_count(CPUID_LEAF_EXTENDED_FEATURES, 0, &eax,
			&cache_snapshot.leaf7_ebx, &ecx, &edx);
	x86_cache_config_t cache_config;
	if(x86_cache_config_from_cpuid(&cache_snapshot, &cache_config) == 0) {
		g_machine_conf.cache_line_bytes = cache_config.line_size;
		g_machine_conf.cache_writeback_method = cache_config.writeback_method;
	}

	//	检测扩展能力和物理地址宽度
	io_cpuid(CPUID_LEAF_EXTENDED_MAX, &eax, &ebx, &ecx, &edx);
	uint32_t max_extended_leaf = eax;
	if(max_extended_leaf < CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES)
		panic("x86_64 extended CPUID leaves are required");
	io_cpuid(CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES, &eax, &ebx, &ecx, &edx);
	if(edx & CPUID_EXTENDED_PROCESSOR_FEATURE_PDPE1GB)
		g_machine_conf.config0 |= MC_0_PDPE1GB;
	uint32_t physical_address_bits = 40;
	if(max_extended_leaf >= CPUID_LEAF_ADDRESS_WIDTH) {
		io_cpuid(CPUID_LEAF_ADDRESS_WIDTH, &eax, &ebx, &ecx, &edx);
		physical_address_bits = eax & 0xff;
	}
	if(physical_address_bits < 32 || physical_address_bits > 52)
		panic("x86_64 invalid physical address width %u", physical_address_bits);
	g_machine_conf.physical_address_bits = physical_address_bits;
	io_wrmsr(MSR_EFER, io_rdmsr(MSR_EFER) | EFER_NXE);

	printk("machine_features:\n");
	printk("  paging: four-level (LA57 rejected)\n");
	printk("  PDPE1GB: %s\n",
				 g_machine_conf.config0 & MC_0_PDPE1GB ? "yes" : "no");
	printk("  physical address bits: %u\n", g_machine_conf.physical_address_bits);
	printk("  cache writeback method=%u line=%u\n",
				 g_machine_conf.cache_writeback_method,
				 g_machine_conf.cache_line_bytes);
	printk("\n");
}

__attribute__((noinline, used)) static void debugger_breakpoint() {
	printk("Waiting for debugger...(image_base: 0x%lx)\n",
				 kmeta_get_image_base());
	asm("jmp .");
}

uintptr_t pagetable_prepare();

[[noreturn]] extern void bootstrap_higher_half(uintptr_t pgd,
																							 uintptr_t addr_mask);

[[noreturn]] void kernel_main(char *load_options);

void higher_half_trampoline(Elf64_Dyn *dynamic_begin,
														Elf64_Dyn *dynamic_end,
														uintptr_t image_base,
														uintptr_t image_end) {
	//	内核基址重定向至内核高半端地址空间
	relocate_kernel(dynamic_begin,
									dynamic_end,
									image_base,
									image_end,
									vmem_higher_half(image_base));

	init_global_list_heads();
	early_serial_register();
	log_flush();

	char *load_options = load_cmdline();

	kernel_main(load_options);
}

EFIAPI
efi_status_t kernel_entry(efi_handle_t image_handle,
													efi_system_table_t *system_table,
													Elf64_Dyn *dynamic,
													uintptr_t image_base,
													Elf64_Dyn *dynamic_end,
													uintptr_t image_end) {
	early_serial_init();

	//	内核基址由0重定向至实际物理地址
	relocate_kernel(dynamic, dynamic_end, image_base, image_end, image_base);

	efi_capture_runtime_env(image_handle, system_table);
	efi_load_protocols();

	if(loaded_image_protocol->image_base != (void *)image_base
		 || loaded_image_protocol->image_size < image_end - image_base)
		panic("efi: loaded-image base/size disagrees with linker extent");

	if(image_base != kmeta_get_image_base()) {
		panic("image_base mismatch(correct: 0x%lx, actual: 0x%lx)\n",
					image_base,
					kmeta_get_image_base());
	}

	printk("kernel loaded at %p\n", (void *)image_base);

	probe_machine_features();

	g_kernel_pgd_paddr = pagetable_prepare();

	int stage_ret = stage_hook_run(STAGE_HOOK_BEFORE_HIGHER_HALF, NULL);
	if(stage_ret != 0)
		panic("efi: pre-higher-half stage failed ret=%d", stage_ret);

	printk("jumping to higher half...\n");

	bootstrap_higher_half(g_kernel_pgd_paddr,
												g_machine_conf.vmem_higher_half_mask);
	__builtin_unreachable();
}
