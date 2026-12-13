#include <kernel/production_init.h>
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <kernel/boot_attachment.h>
#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/process.h>
#include <kernel/root_report.h>
#include <kernel/quota_domain.h>
#include <kernel/root_image_binding.h>
#include <kernel/root_bundle_import.h>
#include <kernel/sched.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>
#include <kernel/panic.h>
#include <kernel/log.h>
#include <utils/memutils.h>
#include <kernel/integration_test.h>
#include <kernel/firmware_window.h>
#include <acpi/table.h>

#if defined(VTD_DENY_ALL_ACTIVATION) || defined(QEMU_INTEGRATION_TEST)
static int production_init_launch(root_bundle_launch_source_t *input, const char **failure_stage);
#endif

#define PRODUCTION_SMOKE_INJECT_INVALID_BOOTSTRAP BIT(0)
#define PRODUCTION_SMOKE_INJECT_KERNEL_FATAL BIT(1)

static void production_init_fail(const char *stage, int error) {
	panic("production init: stage=%s errno=%d", stage, error);
}

#ifndef QEMU_INTEGRATION_TEST
void production_init_bootstrap(void) {
#if defined(VTD_DENY_ALL_ACTIVATION)
	/* 隔离前提：VT-d deny-all 已 ACTIVE。从 TE 起，DMAR scope 内的 requester 不能 DMA 写 root source；
	 * TE 之前的窗口以及此前建立的 Kernel 状态不在该前提覆盖内，见 vtd-deny-all-activation.md 的“覆盖范围”。 */
	root_bundle_launch_source_t launch = {0};
	int source_ret = root_bundle_take_launch_source(&launch);
	if(source_ret != 0) production_init_fail("bundle-owner-transfer", source_ret);
	const char *stage = NULL;
	int ret = production_init_launch(&launch, &stage);
	if(ret != 0) production_init_fail(stage, ret);
#else
	/* 无隔离前提：没有“TE 之后设备不能 DMA 写 source”这一事实时，不得交付 root。
	 * 拒绝发生在 create_root 之前，不留下半成品 root/process/thread。
	 * embedded root 便利路径已删除：缺隔离就是明确不可用，不静默回退。 */
	production_init_fail("source-isolation", -ENOTSUP);
#endif
}
#endif

#if defined(VTD_DENY_ALL_ACTIVATION) || defined(QEMU_INTEGRATION_TEST)
static int production_init_launch(root_bundle_launch_source_t *input, const char **failure_stage) {
	root_bundle_launch_source_t launch = *input;
	root_bundle_plan_t *plan = &launch.plan;
	quota_domain_t *root_domain = NULL;
	process_t *process = NULL;
	thread_t *thread = NULL;
	memory_object_t *objects[ROOT_BUNDLE_INDEX_MAX_SEGMENTS + 4] = {0};
	bool mapped[ROOT_BUNDLE_INDEX_MAX_SEGMENTS + 5] = {0};
	const size_t stack_slot = plan->segment_count;
	const size_t bootstrap_slot = stack_slot + 1;
	const size_t source_slot = stack_slot + 2;
	const size_t report_slot = stack_slot + 3;
	objects[source_slot] = launch.source;
	const char *stage = "root-domain";
	int ret = quota_domain_create_root(&root_domain);
	if(ret != 0) goto fail;
	stage = "process-create";
	ret = process_create_production_bootstrap(root_domain, ROOT_IMAGE_AUDIT_COOKIE, &process);
	if(ret != 0) goto fail;
	INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_PROCESS_CREATED, process);
	for(size_t i = 0; i < plan->segment_count; ++i) {
		const root_bundle_segment_t *s = &plan->segments[i];
		stage = "segment-create-copy-seal";
		ret = root_bundle_create_segment(&launch, i, &objects[i]);
		if(ret != 0) goto fail;
		uint32_t protection = MEMORY_PROT_READ;
		if(s->protection == ROOT_BUNDLE_PROTECTION_RW) protection |= MEMORY_PROT_WRITE;
		if(s->protection == ROOT_BUNDLE_PROTECTION_RX) protection |= MEMORY_PROT_EXEC;
		stage = "segment-map";
		ret = memory_object_map_fixed(&process->address_space, objects[i], s->virtual_address, protection);
		if(ret != 0) goto fail;
		mapped[i] = true;
		INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_MAPPING_INSTALLED, objects[i]);
	}
	stage = "stack-rw-nx";
	ret = memory_object_create(plan->stack_bytes, &objects[stack_slot]);
	if(ret == 0) ret = memory_object_commit(objects[stack_slot]);
	if(ret == 0) ret = memory_object_map_fixed(&process->address_space, objects[stack_slot],
		plan->stack_base, MEMORY_PROT_READ | MEMORY_PROT_WRITE);
	if(ret != 0) goto fail;
	mapped[stack_slot] = true;
	INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_MAPPING_INSTALLED, objects[stack_slot]);
	stage = "bootstrap-create";
	ret = memory_object_create(MEM_4K, &objects[bootstrap_slot]);
	if(ret == 0) ret = memory_object_commit(objects[bootstrap_slot]);
	if(ret != 0) goto fail;
	memory_object_t *bootstrap = objects[bootstrap_slot];
	if(launch.source) {
		stage = "bundle-ro-nx";
		ret = memory_object_map_fixed(&process->address_space, launch.source,
			plan->bundle_address, MEMORY_PROT_READ);
		if(ret != 0) goto fail;
		mapped[source_slot] = true;
		INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_MAPPING_INSTALLED, launch.source);
	}
	uint64_t rsdp_physical = acpi_rsdp_physical();
	if(rsdp_physical && firmware_memory_include_rsdp(rsdp_physical) != 0)
		printk("firmware: RSDP page not admitted to ledger\n");
	firmware_window_t *fw_window = NULL;
	cap_handle_t fwmem_handle = CAP_HANDLE_INVALID;
	uint32_t fwmem_regions = 0;
	bool fwmem_present = false;
	if(firmware_window_create_from_ledger(&fw_window) == 0) {
		fwmem_regions = (uint32_t)firmware_window_region_count(fw_window);
		cap_handle_t handle = CAP_HANDLE_INVALID;
		if(capability_install(&process->capabilities, &fw_window->object,
				ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_MASK,
				CAP_ENTRY_REVOCABLE, &handle) == 0) {
			fwmem_present = true;
			fwmem_handle = handle;
		}
		kobject_put(&fw_window->object);
		fw_window = NULL;
	}
	if(fwmem_present)
		printk("firmware window: regions=%u handle=%lu\n", fwmem_regions,
			(unsigned long)fwmem_handle);
	else
		printk("firmware window: absent\n");
	thread_start_context_t context = {
		.instruction_pointer = plan->entry, .stack_pointer = plan->stack_pointer,
		.stack_base = plan->stack_base, .stack_size = plan->stack_bytes,
		.initial_argument0 = plan->bootstrap_address,
		.initial_argument1 = boot_attachment_size(fwmem_present, true),
		.fs_base = 0,
	};
	stage = "thread-create";
	if((ret = thread_create(process, &context, &thread)) != 0) goto fail;
	cap_handle_t process_self = CAP_HANDLE_INVALID, thread_self = CAP_HANDLE_INVALID;
	cap_handle_t root_handle = CAP_HANDLE_INVALID;
	uint64_t process_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE;
	uint64_t thread_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE;
	stage = "capability-install";
	if((ret = capability_install(&process->capabilities, &process->object, process_rights,
			CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, &process_self)) != 0
		|| (ret = capability_install(&process->capabilities, &thread->object, thread_rights,
			CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, &thread_self)) != 0
		|| (ret = capability_install(&process->capabilities, &root_domain->object,
			ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_MASK,
			CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, &root_handle)) != 0) goto fail;
	/*
	 * root 终止自述槽位：4 页只读不到的 RW/NX 内存，映射进 root，不给 capability。
	 * Kernel 只在 main thread 终止时读一次 size 前缀和其后的文本。
	 */
	const size_t report_bytes
		= ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_BYTES;
	uint64_t report_address = 0;
	stage = "root-report-create";
	ret = memory_object_create(report_bytes, &objects[report_slot]);
	if(ret == 0) ret = memory_object_commit(objects[report_slot]);
	if(ret != 0) goto fail;
	/* 紧跟 bootstrap 页往后找一段空 VA；被判占用就顺延，不猜单一地址。 */
	stage = "root-report-map";
	ret = -EEXIST;
	for(size_t attempt = 0; attempt < 64; ++attempt) {
		uint64_t candidate = plan->bootstrap_address
			+ ROOT_BUNDLE_PAGE_BYTES * (attempt + 1);
		if(candidate & (MEM_4K - 1)) continue;
		ret = memory_object_map_fixed(&process->address_space,
			objects[report_slot], candidate,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE);
		if(ret == 0) { report_address = candidate; break; }
		if(ret != -EEXIST) break;
	}
	if(ret == 0) ret = root_report_bind(objects[report_slot], report_bytes);
	if(ret != 0) goto fail;
	mapped[report_slot] = true;
	INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_MAPPING_INSTALLED,
		objects[report_slot]);
	uint8_t *bootstrap_page
		= (uint8_t *)vmem_higher_half_from_page(
			memory_object_page_at(bootstrap, 0));
	memset(bootstrap_page, 0, MEM_4K);
	boot_attachment_base_t bootstrap_base = {
		.process_self = process_self, .thread_self = thread_self,
		.root_quota_domain = root_handle,
		.boot_timestamp_ns = clocksource_ns(), .boot_generation = 1,
		.page_size = MEM_4K, .user_vaddr_min = USER_VADDR_MIN,
		.user_vaddr_max = USER_VADDR_MAX, .audit_cookie = ROOT_IMAGE_AUDIT_COOKIE,
		.bundle_address = plan->bundle_address, .bundle_bytes = plan->bundle_bytes,
	};
	boot_attachment_fwmem_t fwmem = {
		.handle = fwmem_handle,
		.region_count = fwmem_regions,
		.flags = 0,
		.rsdp_physical = rsdp_physical,
	};
	size_t bootstrap_bytes = 0;
	stage = "bootstrap-list";
	boot_attachment_report_t report = {
		.address = report_address, .capacity = report_bytes,
	};
	if(boot_attachment_build(&bootstrap_base,
			fwmem_present ? &fwmem : NULL, &report, bootstrap_page, MEM_4K,
			&bootstrap_bytes) != 0
			|| bootstrap_bytes != boot_attachment_size(fwmem_present, true)) {
		ret = -EIO;
		goto fail;
	}
	if(ZERO_PRODUCTION_SMOKE_INJECT_MASK & PRODUCTION_SMOKE_INJECT_INVALID_BOOTSTRAP)
		((zero_experimental_construction_bootstrap_attachment_list_t *)
			bootstrap_page)->magic ^= 1;
	stage = "bootstrap-ro-nx";
	ret = memory_object_seal_range(bootstrap, 0, MEM_4K, MEMORY_SEAL_NO_WRITE);
	if(ret == 0) ret = memory_object_map_fixed(&process->address_space, bootstrap,
		plan->bootstrap_address, MEMORY_PROT_READ);
	if(ret != 0) goto fail;
	mapped[bootstrap_slot] = true;
	INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_MAPPING_INSTALLED, bootstrap);
	if(ZERO_PRODUCTION_SMOKE_INJECT_MASK & PRODUCTION_SMOKE_INJECT_KERNEL_FATAL) {
		stage = "smoke-injected-kernel-fatal"; ret = -EIO; goto fail;
	}
	/* mapping 已持有引用，先释放 creator，避免首次运行的退出终态截断交接。 */
	for(size_t i = 0; i <= report_slot; ++i)
		if(objects[i]) kobject_put(&objects[i]->object);
	if(launch.source) printk("root bundle: external mappings installed creator-released=1\n");
	INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_BEFORE_START, thread);
	if((ret = root_main_start(thread)) != 0) {
		int start_error = ret;
		/* INERT 且 mapping 引用仍存活。unmap 后指针不再可用，不 destroy。 */
		for(size_t i = 0; i <= report_slot; ++i)
			if(mapped[i] && memory_object_unmap_in(objects[i], &process->address_space) != 0)
				production_init_fail("thread-start-unmap", -EIO);
		INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_BEFORE_CAP_CLEANUP, process);
		capability_table_destroy(&process->capabilities);
		INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_ROLLBACK_SETTLED, process);
		kobject_put(&thread->object);
		kobject_put(&process->object);
		kobject_put(&root_domain->object);
		*failure_stage = "thread-start";
		return start_error;
	}
	kobject_put(&thread->object);
	kobject_put(&process->object);
	kobject_put(&root_domain->object);
	return 0;
fail:
	/* 尚未 thread_start；按成功 map 的账先撤映射，再 destroy creator。
	 * terminal 前不执行 deferred reap，不能据此声称 target buddy 基线。 */
	for(size_t i = 0; i <= report_slot; ++i) {
		if(mapped[i] && memory_object_unmap_in(objects[i], &process->address_space) != 0)
			production_init_fail("rollback-unmap", -EIO);
		if(objects[i] && memory_object_destroy(objects[i]) != 0)
			production_init_fail("rollback-destroy", -EIO);
	}
	if(process) {
		INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_BEFORE_CAP_CLEANUP, process);
		capability_table_destroy(&process->capabilities);
	}
	if(process) INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_ROLLBACK_SETTLED, process);
	if(thread) kobject_put(&thread->object);
	if(process) kobject_put(&process->object);
	if(root_domain) kobject_put(&root_domain->object);
	*failure_stage = stage;
	return ret;
}
#endif

#ifdef QEMU_INTEGRATION_TEST
int production_init_integration_launch(root_bundle_launch_source_t *launch, const char **stage) {
	return production_init_launch(launch, stage);
}
#endif
