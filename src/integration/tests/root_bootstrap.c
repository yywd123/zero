#include <integration/framework.h>
#include <integration/platform.h>
#include <kernel/production_init.h>
#include <kernel/root_bundle_import.h>
#include <kernel/capability.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/resource_domain.h>
#include <kernel/device_catalog_bootstrap.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/paging.h>
#include <kernel/panic.h>
#include <kernel/log.h>
#include <mm/buddy.h>
#include <mm/vmem.h>
#include <utils/memutils.h>

/* 此 suite 执行同一 bootstrap；只在 integration allocator/stage hook 决定故障。 */
static unsigned fault;
static process_t *observed_process;
static resource_account_t *observed_account;
static unsigned maps, fault_hits;
static bool rollback_seen, start_seen;
static memory_object_t *mapped_objects[8];
static memory_object_t *source_object;
static unsigned pte_installs;

void integration_test_root_bootstrap_stage(root_bootstrap_observation_t point, uintptr_t subject) {
	if(!fault) return;
	if(point == ROOT_BOOTSTRAP_QUOTAS) {
		uint64_t *quotas = (uint64_t *)subject;
		if(fault == 2) quotas[RESOURCE_COMMITTED_PAGES] = 2;
		if(fault >= 4 && fault <= 6) quotas[RESOURCE_CAP_ENTRIES] = fault - 4;
	} else if(point == ROOT_BOOTSTRAP_PROCESS_CREATED) {
		observed_process = (process_t *)subject;
		observed_account = observed_process->resource_account;
		if(!kobject_try_get(&observed_process->object)
				|| !resource_account_try_get(observed_account))
			panic("test: root observation retain failed");
	} else if(point == ROOT_BOOTSTRAP_MAPPING_INSTALLED) {
		maps++;
		memory_object_t *object = (memory_object_t *)subject;
		mapped_objects[maps - 1] = object;
		if(object->object.strong_refs != 2 || list_empty(&object->mappings))
			panic("test: root mapping reference not installed");
	} else if(point == ROOT_BOOTSTRAP_BEFORE_START) {
		thread_t *thread = (thread_t *)subject;
		start_seen = true;
		if(thread->state != THREAD_INERT || thread->scheduler_ref_held
				|| process_state_load(thread->process) != PROCESS_INERT)
			panic("test: partial root runnable before start");
		if(fault == 7) { thread->saved_context->rip = 0; fault_hits++; }
	} else if(point == ROOT_BOOTSTRAP_PTE_INSTALLED) {
		pte_installs++;
	} else if(point == ROOT_BOOTSTRAP_BEFORE_CAP_CLEANUP) {
		unsigned expected = fault >= 4 && fault <= 6 ? fault - 4 : fault == 7 ? 3 : 0;
		unsigned occupied = observed_process->capabilities.occupied;
		/* firmware window cap 在 thread 前安装；没有 ACPI ledger 时不存在。 */
		if(occupied != expected && occupied != expected + 1)
			panic("test: root partial capability install window not reached");
	} else if(point == ROOT_BOOTSTRAP_ROLLBACK_SETTLED) {
		rollback_seen = true;
		/* 在同一 CPU 尚未 reap 的回滚出口直接读对象，不以 creator marker 推断析构。 */
		if(source_object->object.strong_refs != 0
				|| source_object->object.lifecycle != (fault == 7 ? KOBJECT_LIVE : KOBJECT_CLOSING)
								|| !source_object->object.retire_queued || !memory_object_page_at(source_object, 0))
			panic("test: root source deferred ownership missing");
		for(unsigned i = 0; i < maps; ++i) {
			memory_object_t *object = mapped_objects[i];
			if(object->object.strong_refs || object->object.lifecycle != (fault == 7 ? KOBJECT_LIVE : KOBJECT_CLOSING)
					|| !object->object.retire_queued || object->active_operations
										|| !list_empty(&object->mappings) || !memory_object_page_at(object, 0))
				panic("test: root mapping creator/deferred debt mismatch");
		}
		uintptr_t translated;
		if(paging_translate(observed_process->address_space.pgd, 0x5ff000, &translated) == 0
				|| paging_translate(observed_process->address_space.pgd, 0x600000, &translated) == 0)
			panic("test: root partial PTE rollback retained leaf");
		if(!list_empty(&observed_process->address_space.mappings)
				|| observed_process->address_space.active_refs
				|| observed_process->live_thread_count
				|| process_state_load(observed_process) != PROCESS_INERT)
			panic("test: root rollback mapping/active ownership retained");
		uint64_t usage;
		if(resource_account_read(observed_account, RESOURCE_COMMITTED_PAGES, &usage, NULL)
				|| usage || resource_account_read(observed_account, RESOURCE_CAP_ENTRIES, &usage, NULL)
				|| usage)
			panic("test: root rollback charge retained");
	}
}

bool integration_test_root_mapping_metadata_fault(void) {
	if(fault != 1 || maps != 1 || fault_hits) return false;
	fault_hits++;
	return true;
}

static int64_t test_root_bootstrap_rollback(void) {
	/* 此 focused lane 使用真实 target allocator；逐窗口比较同一 buddy 基线。 */
	uint64_t baseline = buddy_allocated_pages();
	for(unsigned window = 1; window <= 7; ++window) {
		fault = window; maps = fault_hits = pte_installs = 0;
		rollback_seen = start_seen = false;
		observed_process = NULL; observed_account = NULL;
		memset(mapped_objects, 0, sizeof(mapped_objects));
		memory_object_t *source = NULL;
		if(memory_object_create(3 * MEM_4K, &source) || memory_object_commit(source))
			panic("test: root source create failed");
				memset((void *)vmem_higher_half_from_page(memory_object_page_at(source, 0)), 0x90, MEM_4K);
		if(memory_object_seal_range(source, 0, 3 * MEM_4K, MEMORY_SEAL_NO_WRITE))
			panic("test: root source seal failed");
		source_object = source;
		root_bundle_launch_source_t launch = { .source = source, .plan = {
			.bundle_bytes = 3 * MEM_4K, .bundle_address = 0x900000,
			.entry = 0x5ff000, .stack_base = 0x700000, .stack_bytes = MEM_4K,
			.stack_pointer = 0x701000 - 16, .bootstrap_address = 0x800000,
			.segment_count = 1, .segments = {{ .source_offset = 0,
				.file_bytes = 16, .memory_bytes = 2 * MEM_4K, .mapping_bytes = 2 * MEM_4K,
				.virtual_address = 0x5ff000, .protection = ROOT_BUNDLE_PROTECTION_RX }}
		}};
		/* 第一页安装后跨 2 MiB 边界，第四个中间页分配失败。 */
		if(window == 3) paging_test_fail_page_table_alloc_after(3);
		const char *stage = NULL;
		int ret = production_init_integration_launch(&launch, &stage);
		paging_test_fail_page_table_alloc_after(-1);
		int expected = window == 1 || window == 3 ? -ENOMEM
			: window == 7 ? -EFAULT : -EDQUOT;
		unsigned expected_maps = window <= 2 ? 1 : window == 3 ? 0
			: window == 7 ? 4 : 3;
		if(ret != expected || !rollback_seen || !observed_process
				|| start_seen != (window == 7) || (window == 1 && fault_hits != 1)
				|| maps != expected_maps || (window == 7 && fault_hits != 1)
				|| (window == 3 && (pte_installs != 1 || maps != 0)))
			panic("test: root rollback window=%u ret=%d expected=%d stage=%s",
				window, ret, expected, stage ? stage : "none");
		/* caller creator 已结算；binding 后另有不可回滚 catalog process 引用。 */
		for(unsigned pass = 0; pass < 8; ++pass) kernel_reap_deferred(256);
		uint64_t processes, threads, pages, caps;
		resource_account_read(observed_account, RESOURCE_PROCESSES, &processes, NULL);
		resource_account_read(observed_account, RESOURCE_THREADS, &threads, NULL);
		resource_account_read(observed_account, RESOURCE_COMMITTED_PAGES, &pages, NULL);
		resource_account_read(observed_account, RESOURCE_CAP_ENTRIES, &caps, NULL);
		if(threads || pages || caps || processes != 1
				|| observed_process->object.strong_refs != (window == 7 ? 2U : 1U))
			panic("test: root deferred account/reference mismatch window=%u", window);
		if(window == 7) {
			/* 不 reset live catalog；通过正常 delivery 释放不可回滚绑定。 */
			capability_table_init(&observed_process->capabilities, CAP_TABLE_DEFAULT_QUOTA);
			capability_table_bind_resource_account(&observed_process->capabilities,
				observed_account, RESOURCE_CAP_ENTRIES);
			int64_t handle = device_catalog_bootstrap_open(observed_process);
			if(handle < 0 || capability_close(&observed_process->capabilities, handle))
				panic("test: root catalog fixture delivery failed");
			capability_table_destroy(&observed_process->capabilities);
		}
		kobject_put(&observed_process->object); observed_process = NULL;
		for(unsigned pass = 0; pass < 8; ++pass) kernel_reap_deferred(256);
		for(size_t category = 0; category < RESOURCE_CATEGORY_COUNT; ++category) {
			uint64_t usage;
			if(resource_account_read(observed_account, category, &usage, NULL) || usage)
				panic("test: root final account debt window=%u category=%lu", window, category);
		}
		resource_account_release(observed_account); observed_account = NULL;
		fault = 0;
		for(unsigned pass = 0; pass < 8; ++pass) kernel_reap_deferred(256);
		if(buddy_allocated_pages() != baseline)
			panic("test: root buddy debt window=%u pages=%lu/%lu", window,
				buddy_allocated_pages(), baseline);
		printk("test: root rollback window=%u stage=%s errno=%d not-started=1 charge=0 baseline=1\n",
			window, stage, ret);
	}
	return 0;
}

static const integration_test_case_t tests[] = {
	{ "root_bootstrap_rollback", test_root_bootstrap_rollback, 1 },
};
const integration_test_suite_t integration_test_root_bootstrap_suite = {
	.name = "root_bootstrap", .tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
