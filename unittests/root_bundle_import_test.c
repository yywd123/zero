#include <kernel/root_bundle_import.h>
#include <kernel/machine_conf.h>
#include <mm/vmem.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include "test.h"
#include "memory_object_fixture.h"

bool root_bundle_import_test(void) {
	/* libzero 使用 -Bsymbolic；避免 executable 的 copy relocation 形成另一份全局。 */
	page_t **library_pages = dlsym(RTLD_NEXT, "g_pages");
	size_t *library_count = dlsym(RTLD_NEXT, "g_pages_nr_entries");
	machine_conf_t *library_conf = dlsym(RTLD_NEXT, "g_machine_conf");
	TEST_CHECK(library_pages && library_count && library_conf);
	page_t *saved_library_pages = *library_pages;
	size_t saved_library_count = *library_count;
	uintptr_t saved_library_mask = library_conf->vmem_higher_half_mask;
	page_t *saved_pages = g_pages;
	uint64_t saved_count = g_pages_nr_entries;
	uintptr_t saved_mask = g_machine_conf.vmem_higher_half_mask;
	uint8_t *backing = aligned_alloc(65536, 65536);
	TEST_CHECK(backing != NULL);
	page_t metadata[16] = {0};
	g_pages = metadata;
	g_pages_nr_entries = 16;
	g_machine_conf.vmem_higher_half_mask = (uintptr_t)backing;
	*library_pages = metadata;
	*library_count = 16;
	library_conf->vmem_higher_half_mask = (uintptr_t)backing;
	/* 故意倒序且不相邻，连续读取 pages[0] 必须被此反例捕获。 */
	page_t *pages[] = {&metadata[9], &metadata[2], &metadata[13]};
	uint8_t seals[] = {MEMORY_SEAL_NO_WRITE, MEMORY_SEAL_NO_WRITE,
		MEMORY_SEAL_NO_WRITE};
	memory_object_t source = {.size = 3 * MEM_4K};
	memory_object_test_seed_flat(&source, pages, seals, 3);
	for(size_t i = 0; i < 3; ++i)
		memset((void *)vmem_higher_half_from_page(pages[i]), 0x30 + i, MEM_4K);
	uint8_t output[MEM_4K + 9];
	TEST_CHECK(root_bundle_source_read(&source, 2 * MEM_4K + 7,
		MEM_4K - 2, output, sizeof(output)) == 0);
	TEST_CHECK(output[0] == 0x30 && output[1] == 0x30);
	for(size_t i = 2; i < MEM_4K + 2; ++i) TEST_CHECK(output[i] == 0x31);
	for(size_t i = MEM_4K + 2; i < sizeof(output); ++i)
		TEST_CHECK(output[i] == 0x32);
	memset(output, 0xa5, sizeof(output));
	TEST_CHECK(root_bundle_source_read(&source, 2 * MEM_4K + 7,
		MEM_4K - 2, output, sizeof(output) + 1) != 0);
	TEST_CHECK(output[0] == 0xa5);
	seals[2] = 0;
	source.inline_seals[2] = 0;
	TEST_CHECK(root_bundle_source_read(&source, 2 * MEM_4K + 7,
		0, output, 1) != 0);
	TEST_CHECK(output[0] == 0xa5);
	seals[2] = MEMORY_SEAL_NO_WRITE;
	source.inline_seals[2] = MEMORY_SEAL_NO_WRITE;
	TEST_CHECK(root_bundle_source_read(&source, 3 * MEM_4K + 1,
		0, output, 1) != 0);
	TEST_CHECK(root_bundle_source_read(&source, 0, 0, output, 1) != 0);
	TEST_CHECK(root_bundle_source_read(&source, 2 * MEM_4K + 7,
		SIZE_MAX, output, 1) != 0);
	source.committed = false;
	TEST_CHECK(root_bundle_source_read(&source, 1, 0, output, 1) != 0);
	g_pages = saved_pages;
	g_pages_nr_entries = saved_count;
	g_machine_conf.vmem_higher_half_mask = saved_mask;
	*library_pages = saved_library_pages;
	*library_count = saved_library_count;
	library_conf->vmem_higher_half_mask = saved_library_mask;
	free(backing);
	return true;
}
