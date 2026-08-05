/*
 * UEFI 启动入口
 *
 * 职责: 接收UEFI控制权，串联x86 relocation、machine probe、boot-env capture、
 *       early paging和higher-half切换。
 *
 * 启动流程:
 *   1. kernel_entry()       UEFI → 内核入口完成重定位和特性探测
 *   2. pagetable_prepare()  导入firmware root[0]的稀疏early映射
 *   3. bootstrap_higher_half()  加载新页表并通过长跳转进入 higher half
 *   4. higher_half_trampoline() 在higher half重新重定位并调用kernel_main()
 *
 * 关键约束: 在调用 ExitBootServices() 之前（在 pmem_init() 中完成）,
 *           只能使用 UEFI 提供的 AllocatePages/AllocatePool 分配内存
 *
 * 详见 doc/learning/boot-flow.md
 */
#include "kernel/panic.h"
#include <efi/efi.h>
#include <boot/efi_environment.h>
#include <boot/environment.h>
#include <boot/relocation.h>
#include <kernel/machine_conf.h>
#include <kernel/paging.h>
#include <kernel/stage_hook.h>
#include <kernel/global_state.h>

#include <mm/vmem.h>

#include <drv/early_serial.h>
#include <utils/debug.h>

#include <third-party/musl/elf.h>


__attribute__((noinline, used)) static void debugger_breakpoint() {
	printk("Waiting for debugger...(image_base: 0x%lx)\n",
				 kmeta_get_image_base());
	asm("jmp .");
}

uintptr_t pagetable_prepare(const boot_page_allocator_ops_t *allocator,
	void *allocator_private);

static int prepare_page_table(void *consumer_private,
		const boot_page_allocator_ops_t *allocator,
		void *allocator_private) {
	uintptr_t *out_pgd = consumer_private;
	*out_pgd = pagetable_prepare(allocator, allocator_private);
	return *out_pgd ? 0 : -ENOMEM;
}

[[noreturn]] extern void bootstrap_higher_half(uintptr_t pgd,
																							 uintptr_t addr_mask);

[[noreturn]] void kernel_main(void);

void higher_half_trampoline(Elf64_Dyn *dynamic_begin,
														Elf64_Dyn *dynamic_end,
														uintptr_t image_base,
														uintptr_t image_end) {
	//	内核基址重定向至内核高半端地址空间
	x86_boot_relocate(dynamic_begin,
									dynamic_end,
									image_base,
									image_end,
									vmem_higher_half(image_base));

	kernel_global_state_init();
	early_serial_register();
	log_flush();

	kernel_main();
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
	x86_boot_relocate(dynamic, dynamic_end, image_base, image_end, image_base);

	if(image_base != kmeta_get_image_base()) {
		panic("image_base mismatch(correct: 0x%lx, actual: 0x%lx)\n",
					image_base,
					kmeta_get_image_base());
	}

	debug_msg("kernel loaded at 0x%lx\n", image_base);

	x86_boot_probe_machine();
	int boot_env_ret = efi_boot_env_begin(image_handle, system_table,
		image_base, image_end);
	if(boot_env_ret != 0)
		panic("efi: boot environment begin failed: %d", boot_env_ret);

	boot_env_ret = boot_env_with_page_allocator(prepare_page_table,
		&g_kernel_pgd_paddr);
	if(boot_env_ret != 0)
		panic("efi: early page-table preparation failed: %d", boot_env_ret);

	int stage_ret = stage_hook_run(STAGE_HOOK_BEFORE_HIGHER_HALF, NULL);
	if(stage_ret != 0)
		panic("efi: pre-higher-half stage failed ret=%d", stage_ret);

	debug_msg("jumping to higher half...\n");

	//	跳转到higher_half_trampoline
	bootstrap_higher_half(g_kernel_pgd_paddr,
												g_machine_conf.vmem_higher_half_mask);
	__builtin_unreachable();
}
