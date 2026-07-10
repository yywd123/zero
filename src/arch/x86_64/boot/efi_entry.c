#include <efi/efi.h>

#include <kernel/paging.h>

#include <mm/vmem.h>

#include <drv/early_serial.h>

#include <utils/boot_cmdline.h>
#include <utils/math_helper.h>
#include <utils/encoding.h>
#include <utils/lock.h>
#include <utils/debug.h>

#include <elf.h>
#include <cpuid.h>

efi_system_table_t *g_efi_system_table = NULL;
efi_handle_t g_efi_image_handle = NULL;

extern list_node_t __global_list_heads_begin[];
extern list_node_t __global_list_heads_end[];

static void init_global_list_heads() {
	size_t nr = __global_list_heads_end - __global_list_heads_begin;

	for(size_t i = 0; i < nr; ++i) list_init(&__global_list_heads_begin[i]);
}

machine_conf_t g_machine_conf = {0};

static char *load_cmdline() {
	efi_boot_services_t *bs = g_efi_system_table->boot_services;
	efi_loaded_image_protocol_t *lip = NULL;
	guid_t lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;

	USING(bs->open_protocol, open_protocol);
	USING(bs->allocate_pages, allocate_pages);

	status_t status = open_protocol(g_efi_image_handle,
																	&lip_guid,
																	(void **)&lip,
																	NULL,
																	NULL,
																	EFI_OPEN_PROTOCOL_GET_PROTOCOL);

	if(status || !lip) return NULL;

	int load_options_len = lip->load_options_size / sizeof(uint16_t);
	if(load_options_len == 0) return NULL;

	uint16_t *utf16 = (uint16_t *)lip->load_options;

	uint64_t output_len =
			encoding_ucs2_to_utf8(utf16, load_options_len, NULL, INT32_MAX) + 1;
	uint64_t nr_pages = math_roundup(output_len, MEM_4K);
	char *buf = NULL;
	status = allocate_pages(
			EfiAllocateAnyPages, EfiLoaderData, nr_pages, (void **)&buf);
	if(status) panic("boot_cmdline: AllocatePages failed\n");

	int out_len = encoding_ucs2_to_utf8(utf16, load_options_len, buf, output_len);
	if(out_len < 0) panic("boot_cmdline: invalid UTF-16 in load_options\n");
	buf[out_len] = 0;

	return buf;
}

static void relocate_kernel(Elf64_Dyn *dynamic, uintptr_t image_base) {
	int64_t total_size = 0;
	uint64_t entry_size = 0;
	Elf64_Rela *rela = NULL;
	for(Elf64_Dyn *p = dynamic; p->d_tag != DT_NULL; ++p) {
		if(p->d_tag == DT_RELA) {
			rela = (Elf64_Rela *)(image_base + p->d_un.d_ptr);
		}

		if(p->d_tag == DT_RELASZ) total_size = p->d_un.d_val;
		if(p->d_tag == DT_RELAENT) entry_size = p->d_un.d_val;
	}

	while(total_size > 0) {
		if(ELF64_R_TYPE(rela->r_info) == R_X86_64_NONE) break;

		if(ELF64_R_TYPE(rela->r_info) == R_X86_64_RELATIVE) {
			*(uint64_t *)(image_base + rela->r_offset) = image_base + rela->r_addend;
		}

		rela = (Elf64_Rela *)((uintptr_t)rela + entry_size);
		total_size -= entry_size;
	}
}

void probe_machine_features() {
	//	检测 LA57
	uint64_t cr4;
	uintptr_t vmem_higher_half_mask = 0xFFFF800000000000;
	asm volatile("mov %%cr4, %0" : "=r"(cr4));
	if(cr4 & (1 << 12)) {
		g_machine_conf.config0 |= MC_0_USE_LA57;
		vmem_higher_half_mask = 0xFF00000000000000ULL;
	}
	g_machine_conf.vmem_higher_half_mask = vmem_higher_half_mask;

	//	检测 PDPE1GB
	uint32_t eax, ebx, ecx, edx;
	__cpuid(0x80000001, eax, ebx, ecx, edx);
	if(edx & (1 << 26)) g_machine_conf.config0 |= MC_0_PDPE1GB;

	printk("machine_features:\n");
	printk("  LA57: %s\n",
								g_machine_conf.config0 & MC_0_USE_LA57 ? "yes" : "no");
	printk("  PDPE1GB: %s\n",
								g_machine_conf.config0 & MC_0_PDPE1GB ? "yes" : "no");
	printk("\n");
}

__attribute__((noinline, used)) static void debugger_breakpoint() {
	printk("Waiting for debugger...(image_base: 0x%lx)\n",
								kmeta_get_image_base());
	asm("jmp .");
}

// early_pagetable.c
uintptr_t pagetable_prepare();

// entry.S
[[noreturn]] extern void bootstrap_higher_half(uintptr_t pgd,
																							 uintptr_t addr_mask);

// main.c
status_t kernel_main(char *load_options);

void higher_half_trampoline(Elf64_Dyn *dynamic, uintptr_t image_base) {
	relocate_kernel(dynamic, vmem_higher_half(image_base));
	init_global_list_heads();

	early_serial_register();

	char *load_options = load_cmdline();

	kernel_main(load_options);
}

EFIAPI
efi_status_t kernel_entry(efi_handle_t image_handle,
													efi_system_table_t *system_table,
													Elf64_Dyn *dynamic,
													uintptr_t image_base) {
	relocate_kernel(dynamic, image_base);

	if(image_base != kmeta_get_image_base()) {
		panic("image_base mismatch(correct: 0x%lx, actual: 0x%lx)\n",
					image_base,
					kmeta_get_image_base());
	}

	printk("kernel loaded at %p\n", (void *)image_base);

	probe_machine_features();

	// debugger_breakpoint();

	g_efi_image_handle = image_handle;
	g_efi_system_table = system_table;

	g_kernel_pgd_paddr = pagetable_prepare();

	printk("jumping to higher half...\n");

	bootstrap_higher_half(g_kernel_pgd_paddr,
												g_machine_conf.vmem_higher_half_mask);
	__builtin_unreachable();
}

