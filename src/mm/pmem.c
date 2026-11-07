/*
 * pmem -- 物理内存元数据管理
 *
 * 职责: 从启动环境内存条目发现可用物理内存,建立 page_t 元数据数组,
 *       将可用区域注册到 buddy allocator,并设置 higher-half 虚拟地址映射
 *
 * 调用时机: kernel_main() 初始化阶段,在 buddy_init() 之后、kmalloc_init() 之前
 * 关键状态: g_pages / g_pages_nr_entries 建立后不可缩减
 *
 * 详见 doc/learning/memory-layers.md
 */
#include <mm/pmem.h>
#include <mm/vmem.h>
#include <mm/buddy.h>
#include <mm/firmware_memory.h>

#include <kernel/log.h>
#include <kernel/paging.h>
#include <kernel/physical_resource_registry.h>

#include <utils/memutils.h>
#include <kernel/panic.h>
#include <utils/math_helper.h>

size_t g_pages_nr_entries = 0;
page_t *g_pages = NULL;

#ifndef NDEBUG
size_t __pmem_validate_pfn(size_t pfn) {
	if(pfn >= g_pages_nr_entries) {
		panic("pfn(%ld) exceeded __mem_map_nentries(%ld)", pfn, g_pages_nr_entries);
	}

	return pfn;
}
#endif

typedef struct pmem_import_context {
	uintptr_t maxaddr;
} pmem_import_context_t;

static int pmem_analyze_entry(void *callback_private,
		const boot_memory_entry_t *entry) {
	pmem_import_context_t *context = callback_private;
	if(entry->page_count > (UINTPTR_MAX >> MEM_4KSHIFT)) return -EOVERFLOW;
	uintptr_t length = (uintptr_t)entry->page_count << MEM_4KSHIFT;
	if(entry->physical_start > UINTPTR_MAX - length) return -EOVERFLOW;
	uintptr_t end = entry->physical_start + length;
	if((entry->attributes & BOOT_MEMORY_MANAGEABLE) && end > context->maxaddr)
		context->maxaddr = end;

	bool runtime_mmio = entry->kind == BOOT_MEMORY_MMIO
		&& (entry->attributes & BOOT_MEMORY_RUNTIME);
	if(length == 0 || entry->kind == BOOT_MEMORY_IO_PORT
			|| (entry->kind == BOOT_MEMORY_MMIO && !runtime_mmio))
		return 0;
	uint32_t kinds = PHYSICAL_RESOURCE_PROTECTED_FIRMWARE;
	(void)firmware_memory_capture(entry);
	if(entry->attributes & BOOT_MEMORY_MANAGEABLE)
		kinds = PHYSICAL_RESOURCE_PROTECTED_RAM
			| PHYSICAL_RESOURCE_PROTECTED_BUDDY;
	if(entry->owner == BOOT_MEMORY_OWNER_KERNEL)
		kinds |= PHYSICAL_RESOURCE_PROTECTED_KERNEL;
	return physical_resource_registry_protect(entry->physical_start, length,
		kinds);
}

static int pmem_import_memory(void *consumer_private,
		const boot_memory_query_ops_t *queries,
		boot_query_scope_t *scope) {
	pmem_import_context_t *context = consumer_private;
	int direct_map_protect = physical_resource_registry_protect(0,
		g_direct_map_phys_limit, PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS);
	if(direct_map_protect != 0)
		return direct_map_protect;
	int ret = queries->for_each(scope, pmem_analyze_entry, context);
	if(ret != 0) return ret;
	g_pages_nr_entries = context->maxaddr >> MEM_4KSHIFT;
	return pmem_do_arch_init(queries, scope);
}

void pmem_init() {
	pmem_import_context_t context = {0};
	firmware_memory_reset();
	int ret = boot_env_with_memory_entries(pmem_import_memory, &context);
	if(ret != 0) panic("pmem: boot memory import failed: %d", ret);
	printk("firmware: ledger regions=%lu complete=%u\n",
		(unsigned long)firmware_memory_region_count(),
		firmware_memory_ledger_complete() ? 1U : 0U);
	buddy_zone_init();
}

void pmem_init_mmap(uintptr_t metadata_alias) {
	assert(g_pages == NULL);

	g_pages = (page_t *)metadata_alias;
	memset(g_pages, 0, g_pages_nr_entries * sizeof(page_t));

	debug_msg("pmem: mmap ready: %p@%ld pages(size %ld pages)\n",
						g_pages,
						g_pages_nr_entries,
						math_roundup(g_pages_nr_entries * sizeof(page_t), 0x1000)
								>> MEM_4KSHIFT);
}
