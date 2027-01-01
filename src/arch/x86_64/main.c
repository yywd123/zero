#include <boot/environment.h>

#include <kernel/apic.h>
#include <kernel/ioapic.h>
#include <kernel/cpu.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif
#include <kernel/sched.h>
#include <kernel/syscall.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/device_graph.h>
#include <kernel/boot_dump.h>
#include <kernel/boot_nonce.h>
#include <kernel/diagnostic_record.h>
#ifndef QEMU_INTEGRATION_TEST
#include <kernel/production_init.h>
#include <kernel/root_bundle_import.h>
#endif

#include <mm/kmalloc.h>

#include <drv/pci.h>
#include <drv/hpet.h>

#include <utils/memutils.h>
#include <kernel/panic.h>

#include <kernel/meta.h>

#include <acpi/acpi.h>
#include <acpi/dmar.h>
#include <kernel/vtd.h>
#include <kernel/vtd_boot_rmrr.h>

#define IDLE_REAPER_BUDGET 16

static guarded_stack_mapping_t bsp_bootstrap_stack;

static int complete_bootstrap_address_space(void *consumer_private) {
	(void)consumer_private;
	uintptr_t cr3;
	asm volatile("mov %%cr3, %0" : "=r"(cr3));
	return cr3 == g_kernel_pgd_paddr ? 0 : -EIO;
}

static int complete_canonical_mapping(void *consumer_private) {
	(void)consumer_private;
	if(pmem_withheld_range_count() != 0) return -ENOTSUP;
	paging_direct_map_finalize_nx();
	return pmem_close_withheld_iteration();
}

static int complete_all_manageable_memory(void *consumer_private) {
	(void)consumer_private;
	return pmem_publish_withheld_memory();
}

static int complete_deferred_reclaim(void *consumer_private) {
	(void)consumer_private;
	return 0;
}

[[noreturn]] extern void arch_switch_stack_and_call(
	void (*entry)(const char *), const char *argument, uintptr_t stack_top);

[[noreturn]] static void kernel_main_guarded(const char *load_options);

void show_mem_usage(const char *msg) {
	uint64_t total = buddy_total_pages();
	uint64_t allocated = buddy_allocated_pages();
	printk("%s\n", msg);
	printk("memory usage: %ldpages/%ldpages(%.1f%% used)\n",
				 allocated,
				 total,
				 total ? 100. * allocated / total : 0.);
}

[[noreturn]] void kernel_main(void) {
	x86_boot_nonce_init();
	diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_KERNEL_ENTER, 0,
		DIAGNOSTIC_RECORD_FLAG_PERCPU_UNAVAILABLE
			| DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE, 0, 0, 0, 0);
	paging_cache_type_init();
	if(boot_env_complete_bootstrap_address_space(
			complete_bootstrap_address_space, NULL) != 0)
		panic("kernel: bootstrap address-space handoff failed");
	size_t load_options_length;
	const char *load_options = boot_env_command_line(&load_options_length);
	if(!load_options || load_options[load_options_length] != 0)
		panic("kernel: boot command line is unavailable");
	g_load_option = load_options;

	printk("zero version '%s' (%s)\n", kmeta_get_version_id(), BUILD_TRIPLE);
	printk("kernel load option: [%s]\n", g_load_option);

	buddy_init();
	pmem_init();
	if(boot_env_complete_canonical_physical_mapping(
			complete_canonical_mapping, NULL) != 0
			|| boot_env_complete_all_manageable_memory(
				complete_all_manageable_memory, NULL) != 0
			|| boot_env_complete_deferred_reclaim(
				complete_deferred_reclaim, NULL) != 0)
		panic("kernel: boot memory handoff completion failed");
	slub_init();
	kmalloc_init();
	diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_MEMORY_READY, 0,
		DIAGNOSTIC_RECORD_FLAG_PERCPU_UNAVAILABLE
			| DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE, 0, 0, 0, 0);
#ifdef QEMU_INTEGRATION_TEST
	if(integration_test_manifest_import_boot_payload() != 0)
		panic("kernel: integration manifest is unavailable or invalid");
#endif
	/* BUILDING 只取得 ledger 描述；首次 memory-object commit 留到 CPU/隔离 ready。 */
#if defined(EXTERNAL_ROOT) && !defined(QEMU_INTEGRATION_TEST)
	if(root_bundle_capture_boot_source() != 0)
		panic("kernel: root bundle physical source invalid");
#endif
	if(paging_thread_kernel_stack_alloc(&bsp_bootstrap_stack) != 0)
		panic("kernel: failed to allocate guarded BSP stack");
	arch_switch_stack_and_call(kernel_main_guarded, load_options,
		bsp_bootstrap_stack.usable_top);
}

[[noreturn]] static void kernel_main_guarded(const char *load_options) {
	(void)load_options;
	diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_GUARDED_STACK, 0,
		DIAGNOSTIC_RECORD_FLAG_PERCPU_UNAVAILABLE
			| DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE,
		bsp_bootstrap_stack.usable_bottom, bsp_bootstrap_stack.usable_top, 0, 0);

	acpi_init();
	if(boot_env_finalize() != 0)
		panic("kernel: boot environment finalization failed");
	hpet_time_source_init();

	apic_init();
	ioapic_init();

	cpu_init_self();
	per_cpu->bootstrap_stack = bsp_bootstrap_stack;
	per_cpu->flags |= CPU_BSP;
	intr_init();
	intr_load_idt();
	cpu_mark_diagnostic_ready();
	diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_BSP_DIAGNOSTIC_READY, 0,
		DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE,
		per_cpu->apic_id, 0, 0, 0);
	paging_init_smp();

	pci_topology_init();

	/* 只建立 DMAR 能力快照与 activation plan；不需要 PCI 拓扑。 */
	dmar_runtime_prepare();

	/*
	 * 设备发现已交给用户态服务：Kernel 不再加载 AML、不再遍历 namespace。
	 * 因此这里没有 PCI root 发现，也不发布 device graph——这是已登记的缺口，
	 * 不是静默降级。requester 审计移到设备认领时刻（A2）。
	 */
	diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_ACPI_READY, 0,
		DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE,
		per_cpu->apic_id, 0, 0, 0);
#if (defined(EXTERNAL_ROOT) || defined(VTD_DENY_ALL_ACTIVATION)) && !defined(ZERO_HOST_TEST)
#if defined(VTD_DENY_ALL_ACTIVATION)
	pci_endpoint_quiesce_receipt_t pci_quiesce_receipt;
	int pci_quiesce_ret = pci_quiesce_endpoints_before_vtd(
		&pci_quiesce_receipt);
	if(pci_quiesce_ret != 0)
		panic("pci: pre-VT-d endpoint quiesce failed error=%d",
			pci_quiesce_ret);
	printk("pci: pre-vtd quiesce endpoints=%u cleared=%u skipped=%u\n",
		pci_quiesce_receipt.endpoints_checked,
		pci_quiesce_receipt.bus_master_cleared,
		pci_quiesce_receipt.non_endpoints_skipped);
	const vtd_activation_plan_t *vtd_plan = vtd_runtime_activation_plan();
	const dmar_register_windows_t *vtd_windows = dmar_runtime_register_windows();
	static pci_topology_snapshot_t boot_rmrr_pci_snapshot;
	int snapshot_ret = pci_topology_snapshot_capture(&boot_rmrr_pci_snapshot);
	if(snapshot_ret != 0)
		panic("pci: boot snapshot failed error=%d", snapshot_ret);
	int rmrr_ret = vtd_boot_rmrr_prepare(vtd_plan,
		dmar_runtime_topology(), &boot_rmrr_pci_snapshot);
	if(rmrr_ret != 0)
		panic("vtd: boot rmrr preserve prepare failed error=%d", rmrr_ret);
	int vtd_activation_ret = (!vtd_plan || !vtd_windows) ? -EINVAL
		: vtd_runtime_activate_deny_all(vtd_plan, NULL, vtd_windows);
	if(vtd_activation_ret != 0) {
		vtd_runtime_state_t state = vtd_runtime_state();
		printk("vtd: activation failed error=%d plan=%d windows=%d plan_state=%d dmar_state=%d isolation=off mode=TRUSTED_UNISOLATED\n",
			vtd_activation_ret, vtd_plan != NULL, vtd_windows != NULL,
			(int)vtd_runtime_plan_state(), (int)dmar_runtime_state());
		if(state == VTD_RUNTIME_FATAL_STOP)
			panic("kernel: VT-d deny-all activation fatal error=%d", vtd_activation_ret);
	}
#endif
#if defined(EXTERNAL_ROOT) && !defined(QEMU_INTEGRATION_TEST)
	int root_bundle_ret = root_bundle_import_source();
	if(root_bundle_ret != 0)
		panic("kernel: root bundle import failed error=%d", root_bundle_ret);
#endif
#endif
	sched_init();
	syscall_init();
	sched_init_cpu();
	/* Fatal-stop availability is not an all-AP-ready publication. */
	apic_mark_nmi_stop_available();
	apic_start_timer();
	cpu_wakeup_all_ap();
	diagnostic_record_publish(DIAGNOSTIC_EVENT_BOOT_RUNTIME_READY, 0,
		DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE,
		per_cpu->apic_id, 0, 0, 0);
	boot_dump_print();

#ifdef QEMU_INTEGRATION_TEST
	integration_test_run();
#else
	diagnostic_record_publish(DIAGNOSTIC_EVENT_ROOT_IMAGE_BEGIN, 0,
		DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE,
		per_cpu->apic_id, 0, 0, 0);
	production_init_bootstrap();
	diagnostic_record_publish(DIAGNOSTIC_EVENT_PRODUCTION_READY, 0,
		DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE,
		per_cpu->apic_id, 0, 0, 0);
#endif

	while(1) {
		kernel_reap_deferred(IDLE_REAPER_BUDGET);
		asm volatile("hlt");
	}
}
