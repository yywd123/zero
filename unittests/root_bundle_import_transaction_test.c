#include <kernel/root_bundle_import.h>
#include <kernel/root_bundle_index.h>
#include <kernel/machine_conf.h>
#include <mm/vmem.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <kernel/cpu.h>
#include <sys/syscall.h>
#include <asm/prctl.h>
#include <unistd.h>
extern long syscall(long number, ...);
extern bool kobject_host_retire(kobject_t *object);
#include "test.h"
#include "memory_object_fixture.h"

void *memory_object_host_allocate(size_t size) { return malloc(size); }
void memory_object_host_free(void *p) { free(p); }

/* 只替换 metadata/page 分配设施；事务、operation、seal、引用及析构均为 production。 */
static void put(uint8_t *p, uint64_t v, size_t n) {
	for(size_t i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
static void fixture(uint8_t *p, size_t bytes) {
	memset(p, 0x71, bytes);
	memset(p, 0, 120);
	memcpy(p, ROOT_BUNDLE_INDEX_MAGIC, 16);
	put(p + 16, 120, 4); put(p + 20, 1, 4); put(p + 24, bytes, 8);
	put(p + 32, 0x400000, 8); put(p + 40, 0x700000, 8);
	put(p + 48, 4096, 8); put(p + 56, 0x800000, 8);
	put(p + 64, 0x900000, 8); put(p + 80, 120, 8);
	put(p + 88, 16, 8); put(p + 96, 0x400000, 8);
	put(p + 104, 4096, 8); put(p + 112, 5, 4);
}

#define CHECK(condition) do { if(!(condition)) { \
 fprintf(stderr, "    %s:%d: 检查失败: %s\n", __FILE__, __LINE__, #condition); \
 ok = false; goto cleanup; } } while(0)

static bool transaction_fixture(unsigned fail_stage) {
 bool ok = true, gs_installed = false, retire_installed = false;
 bool directmap_installed = false, allocator_installed = false;
 page_t **lp = NULL, *saved_lp = NULL, *saved_p = NULL;
 size_t *lc = NULL, saved_lc = 0, saved_c = 0;
 machine_conf_t *lm = NULL;
 uintptr_t saved_lm = 0, saved_m = 0;
 uint8_t *backing = NULL;
 page_t *metadata = NULL;
 cpu_t cpu = {0};
 cpu.self = &cpu;
 unsigned long saved_gs;
 CHECK(syscall(SYS_arch_prctl, ARCH_GET_GS, &saved_gs) == 0);
 CHECK(syscall(SYS_arch_prctl, ARCH_SET_GS, &cpu) == 0);
 gs_installed = true;
 /* 只是"一个够大的样本"：bundle 没有字节预算了，这个数字不参与判据。 */
#define SAMPLE_BYTES (512u * 1024u)

/* 暂停既有同步 host retire adapter，执行真实 production queue/reaper。 */
 kobject_set_test_retire(NULL);
 retire_installed = true;
 CHECK(fail_stage != 1);
	lp = dlsym(RTLD_NEXT, "g_pages");
	lc = dlsym(RTLD_NEXT, "g_pages_nr_entries");
	lm = dlsym(RTLD_NEXT, "g_machine_conf");
	CHECK(lp && lc && lm);
	saved_lp = *lp; saved_p = g_pages;
	saved_lc = *lc; saved_c = g_pages_nr_entries;
	saved_lm = lm->vmem_higher_half_mask;
	saved_m = g_machine_conf.vmem_higher_half_mask;
	/* 128 倒序非相邻 copy 页；provider 另放后面的连续 physical extent。 */
	const size_t capacity = 4 * SAMPLE_BYTES;
	backing = aligned_alloc(capacity, capacity);
	metadata = calloc(capacity / MEM_4K, sizeof(*metadata));
	CHECK(backing && metadata);
	*lp = g_pages = metadata; *lc = g_pages_nr_entries = capacity / MEM_4K;
	lm->vmem_higher_half_mask = g_machine_conf.vmem_higher_half_mask = (uintptr_t)backing;
	directmap_installed = true;
 CHECK(fail_stage != 2);
	uint8_t *provider = backing + 3 * SAMPLE_BYTES;
	const size_t bytes = 2 * MEM_4K + 7;
	fixture(provider, bytes);
    /* 段消费者独立 creator：只替换页/metadata设施，执行真实 create/commit/read/seal/destroy。 */
    page_t *source_pages[] = { &metadata[384], &metadata[385], &metadata[386] };
    uint8_t source_seals[] = { MEMORY_SEAL_NO_WRITE, MEMORY_SEAL_NO_WRITE, MEMORY_SEAL_NO_WRITE };
    memory_object_t private_source = { .size = 3 * MEM_4K };
    memory_object_test_seed_flat(&private_source, source_pages, source_seals, 3);
    root_bundle_launch_source_t private_launch = { .source = &private_source,
        .plan = { .bundle_bytes = bytes, .segment_count = 1,
            .segments = {{ .source_offset = MEM_4K - 2, .file_bytes = MEM_4K + 9,
                .memory_bytes = 2 * MEM_4K + 11, .mapping_bytes = 3 * MEM_4K,
                .protection = ROOT_BUNDLE_PROTECTION_RX }} } };
    for(unsigned failure = 0; failure < 6; ++failure) {
        CHECK(memory_object_host_test_begin(failure == 0 ? 0 : -1,
            failure >= 1 && failure <= 3 ? (int)failure - 1 : -1,
            failure == 4) == 0);
        allocator_installed = true;
        if(failure == 5) {
            source_seals[2] = 0;
            private_source.inline_seals[2] = 0;
        }
        memory_object_t *out = (void *)(uintptr_t)0x1234;
        CHECK(root_bundle_create_segment(&private_launch, 0, &out)
            == (failure <= 3 ? -ENOMEM : failure == 4 ? -EIO : -EPERM));
        CHECK(out == (void *)(uintptr_t)0x1234);
        source_seals[2] = MEMORY_SEAL_NO_WRITE;
        private_source.inline_seals[2] = MEMORY_SEAL_NO_WRITE;
        kobject_reap(128);
        memory_object_host_test_stats_t stats = memory_object_host_test_stats();
        CHECK(stats.metadata_live == 0 && stats.pages_live == 0 && stats.invalid_page_frees == 0);
        CHECK(stats.page_allocations == stats.page_frees);
    }
	/* create 只分配对象 metadata；后续页/seal 失败由上一循环覆盖。 */
	for(int failure = 0; failure < 1; ++failure) {
		CHECK(memory_object_host_test_begin(failure, -1, false) == 0);
        allocator_installed = true;
		CHECK(root_bundle_import_host_test_reset(3 * SAMPLE_BYTES, bytes) == 0);
		CHECK(root_bundle_import_host_test_run() == -ENOMEM);
		CHECK(root_bundle_import_host_test_source() == NULL);
		memory_object_t *retired = memory_object_host_test_last_object();
        if(retired) {
            CHECK(retired->object.strong_refs == 0);
            CHECK(retired->object.lifecycle == KOBJECT_CLOSING && retired->object.retire_queued);
            CHECK(memory_object_host_test_stats().releases == 0);
        }
        if(memory_object_host_test_last_object())
            CHECK(memory_object_host_test_begin(0, 0, true) == -EBUSY);
        kobject_reap(128);
		memory_object_host_test_stats_t s = memory_object_host_test_stats();
		CHECK(s.invalid_page_frees == 0 && s.metadata_live == 0 && s.pages_live == 0);
		CHECK(s.releases == (failure == 3 ? 1U : 0U));
		if(s.releases) CHECK(s.released_refs == 0 && s.released_closing);
	}
	for(int failure = 0; failure < 3; ++failure) {
		CHECK(memory_object_host_test_begin(-1, failure, false) == 0);
        allocator_installed = true;
		CHECK(root_bundle_import_host_test_reset(3 * SAMPLE_BYTES, bytes) == 0);
		CHECK(root_bundle_import_host_test_run() == -ENOMEM);
		CHECK(root_bundle_import_host_test_source() == NULL);
		memory_object_t *retired = memory_object_host_test_last_object();
        if(retired) {
            CHECK(retired->object.strong_refs == 0);
            CHECK(retired->object.lifecycle == KOBJECT_CLOSING && retired->object.retire_queued);
            CHECK(memory_object_host_test_stats().releases == 0);
        }
        if(memory_object_host_test_last_object())
            CHECK(memory_object_host_test_begin(0, 0, true) == -EBUSY);
        kobject_reap(128);
		memory_object_host_test_stats_t s = memory_object_host_test_stats();
		CHECK(s.page_allocations == (size_t)failure && s.page_frees == (size_t)failure);
		CHECK(s.invalid_page_frees == 0 && s.metadata_live == 0 && s.pages_live == 0 && s.releases == 1);
		CHECK(s.released_refs == 0 && s.released_closing);
	}
	for(unsigned failure = 0; failure < 2; ++failure) {
		fixture(provider, bytes);
		if(failure) provider[0] ^= 1;
		CHECK(memory_object_host_test_begin(-1, -1, failure == 0) == 0);
        allocator_installed = true;
		CHECK(root_bundle_import_host_test_reset(3 * SAMPLE_BYTES, bytes) == 0);
		CHECK(root_bundle_import_host_test_run() == (failure ? -EINVAL : -EIO));
        CHECK(memory_object_host_test_stats().pages_live == 3);
        CHECK(memory_object_host_test_stats().metadata_live == 1);
        CHECK(fail_stage != 4);
		CHECK(root_bundle_import_host_test_source() == NULL);
		memory_object_t *retired = memory_object_host_test_last_object();
        if(retired) {
            CHECK(retired->object.strong_refs == 0);
            CHECK(retired->object.lifecycle == KOBJECT_CLOSING && retired->object.retire_queued);
            CHECK(memory_object_host_test_stats().releases == 0);
        }
        if(memory_object_host_test_last_object())
            CHECK(memory_object_host_test_begin(0, 0, true) == -EBUSY);
        kobject_reap(128);
		memory_object_host_test_stats_t s = memory_object_host_test_stats();
        CHECK(s.invalid_page_frees == 0);
		CHECK(s.page_allocations == 3 && s.page_frees == 3 && s.releases == 1);
		CHECK(s.invalid_page_frees == 0 && s.metadata_live == 0 && s.pages_live == 0);
		CHECK(s.released_refs == 0 && s.released_closing);
	}
	const size_t sizes[] = {bytes, SAMPLE_BYTES};
	for(size_t n = 0; n < TEST_ARRAY_SIZE(sizes); ++n) {
		fixture(provider, sizes[n]);
		CHECK(memory_object_host_test_begin(-1, -1, false) == 0);
        allocator_installed = true;
		CHECK(root_bundle_import_host_test_reset(3 * SAMPLE_BYTES, sizes[n]) == 0);
		CHECK(root_bundle_import_host_test_run() == 0);
        CHECK(fail_stage != 3);
		memory_object_t *source = root_bundle_import_host_test_source();
		CHECK(source && source->object.strong_refs == 1 && source->object.lifecycle == KOBJECT_LIVE);
        memory_object_host_test_stats_t before = memory_object_host_test_stats();
        CHECK(root_bundle_import_host_test_reset(0, 1) == -EBUSY);
        CHECK(root_bundle_import_host_test_source() == source && source->object.strong_refs == 1);
        CHECK(memory_object_host_test_begin(0, 0, true) == -EBUSY);
        memory_object_host_test_stats_t after = memory_object_host_test_stats();
        CHECK(before.metadata_live == after.metadata_live && before.pages_live == after.pages_live
            && before.page_allocations == after.page_allocations && before.page_frees == after.page_frees
            && before.releases == after.releases && before.invalid_page_frees == after.invalid_page_frees
            && before.released_refs == after.released_refs && before.released_closing == after.released_closing
            && before.enabled == after.enabled);
		CHECK(source->committed && !source->committing && source->active_operations == 0);
		CHECK(root_bundle_import_host_test_run() == -EPERM);
		CHECK(root_bundle_import_host_test_source() == source);
		uint8_t copy[MEM_4K + 9];
		CHECK(root_bundle_source_read(source, sizes[n], MEM_4K - 2, copy, sizeof(copy)) == 0);
		CHECK(!memcmp(copy, provider + MEM_4K - 2, sizeof(copy)));
		for(size_t i = 0; i < source->nr_pages; ++i)
			CHECK(memory_object_seal_at(source, i) == MEMORY_SEAL_NO_WRITE);
		if(n == 0) {
			const uint8_t *tail = (void *)vmem_higher_half_from_page(
				memory_object_page_at(source, 2));
			for(size_t i = 7; i < MEM_4K; ++i) CHECK(tail[i] == 0);
		}
		size_t metadata_pages =
			(source->nr_pages > MEMORY_OBJECT_INLINE_EXTENTS ? 1 : 0)
			+ (source->nr_pages > MEMORY_OBJECT_INLINE_SEALS ? 1 : 0);
		CHECK(memory_object_host_test_stats().pages_live
			== source->nr_pages + metadata_pages);
        if(n == 0) {
            root_bundle_launch_source_t launch = { .source = source };
            uint8_t prefix[120];
            CHECK(root_bundle_source_read(source, sizes[n], 0, prefix, sizeof(prefix)) == 0);
            CHECK(root_bundle_index_verify(prefix, sizeof(prefix), sizes[n],
                USER_VADDR_MIN, USER_VADDR_MAX, &launch.plan) == ROOT_BUNDLE_INDEX_OK);
            /* 真实跨页 file copy + BSS + 页尾；不假设 source/target 任一连续。 */
            launch.plan.segments[0].source_offset = MEM_4K - 2;
            launch.plan.segments[0].file_bytes = MEM_4K + 9;
            launch.plan.segments[0].memory_bytes = 2 * MEM_4K + 11;
            launch.plan.segments[0].mapping_bytes = 3 * MEM_4K;
            memory_object_t *segment = NULL;
            CHECK(root_bundle_create_segment(&launch, 0, &segment) == 0);
            CHECK(segment && segment->object.strong_refs == 1);
            for(size_t i = 0; i < 3 * MEM_4K; ++i) {
                const uint8_t *page = (void *)vmem_higher_half_from_page(
                    memory_object_page_at(segment, i / MEM_4K));
                CHECK(page[i & MEM_4KMASK] == (i < MEM_4K + 9 ? provider[MEM_4K - 2 + i] : 0));
                CHECK(memory_object_seal_at(segment, i / MEM_4K)
                    == (MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL));
            }
            CHECK(memory_object_destroy(segment) == 0);
            kobject_reap(128);
            size_t metadata_pages =
                (source->nr_pages > MEMORY_OBJECT_INLINE_EXTENTS ? 1 : 0)
                + (source->nr_pages > MEMORY_OBJECT_INLINE_SEALS ? 1 : 0);
            CHECK(memory_object_host_test_stats().pages_live
                == source->nr_pages + metadata_pages);
        }
		if(n == 0) {
            root_bundle_launch_source_t transferred = {0};
            CHECK(root_bundle_take_launch_source(&transferred) == 0);
            CHECK(transferred.source == source && source->object.strong_refs == 1);
            CHECK(root_bundle_import_host_test_source() == NULL);
            root_bundle_launch_source_t sentinel = transferred;
            CHECK(root_bundle_take_launch_source(&sentinel) == -EINVAL);
            CHECK(sentinel.source == source);
            CHECK(memory_object_destroy(transferred.source) == 0);
        } else {
            CHECK(root_bundle_import_host_test_release() == 0);
        }
        size_t expected_pages = (sizes[n] + MEM_4KMASK) / MEM_4K;
        expected_pages += (expected_pages > MEMORY_OBJECT_INLINE_EXTENTS ? 1 : 0)
            + (expected_pages > MEMORY_OBJECT_INLINE_SEALS ? 1 : 0);
        CHECK(memory_object_host_test_stats().pages_live == expected_pages);
        CHECK(root_bundle_import_host_test_source() == NULL);
		memory_object_t *retired = memory_object_host_test_last_object();
        if(retired) {
            CHECK(retired->object.strong_refs == 0);
            CHECK(retired->object.lifecycle == KOBJECT_CLOSING && retired->object.retire_queued);
            CHECK(memory_object_host_test_stats().releases == 0);
        }
        if(memory_object_host_test_last_object())
            CHECK(memory_object_host_test_begin(0, 0, true) == -EBUSY);
        kobject_reap(128);
		memory_object_host_test_stats_t s = memory_object_host_test_stats();
		CHECK(s.invalid_page_frees == 0 && s.metadata_live == 0 && s.pages_live == 0 && s.releases == (n == 0 ? 2U : 1U));
		CHECK(s.released_refs == 0 && s.released_closing);
		/* host 库是 freestanding：真实 retire/reap，只豁免 ring 3 不能执行的 cli。 */
		kobject_reap(128);
		CHECK(memory_object_host_test_stats().pages_live == 0);
	}
cleanup:
 /* 在原 GS、allocator/direct map 环境先 destroy/reap；只有限 reap，不重试坏对象。 */
 if(allocator_installed) {
  if(root_bundle_import_host_test_source()) {
   if(root_bundle_import_host_test_release() != 0) ok = false;
  } else {
   memory_object_t *pending = memory_object_host_test_last_object();
   if(pending && pending->object.lifecycle == KOBJECT_LIVE
       && memory_object_destroy(pending) != 0) ok = false;
  }
  kobject_reap(128);
  memory_object_host_test_stats_t s = memory_object_host_test_stats();
  if(s.metadata_live || s.pages_live || s.invalid_page_frees) ok = false;
  memory_object_host_test_end();
 }
 if(gs_installed && cpu.lockdep_depth != 0) ok = false;
 if(retire_installed) kobject_set_test_retire(kobject_host_retire);
 if(directmap_installed) {
  *lp = saved_lp; *lc = saved_lc; lm->vmem_higher_half_mask = saved_lm;
  g_pages = saved_p; g_pages_nr_entries = saved_c;
  g_machine_conf.vmem_higher_half_mask = saved_m;
 }
 if(gs_installed && syscall(SYS_arch_prctl, ARCH_SET_GS, saved_gs) != 0) ok = false;
 free(metadata); free(backing);
 return ok;
}
#undef CHECK

static bool synchronous_release;
static void restoration_release(kobject_t *object) {
 (void)object;
 synchronous_release = true;
}

bool root_bundle_import_transaction_test(void) {
 page_t **lp = dlsym(RTLD_NEXT, "g_pages");
 size_t *lc = dlsym(RTLD_NEXT, "g_pages_nr_entries");
 machine_conf_t *lm = dlsym(RTLD_NEXT, "g_machine_conf");
 TEST_CHECK(lp && lc && lm);
 page_t *saved_lp = *lp, *saved_p = g_pages;
 size_t saved_lc = *lc, saved_c = g_pages_nr_entries;
 uintptr_t saved_lm = lm->vmem_higher_half_mask;
 uintptr_t saved_m = g_machine_conf.vmem_higher_half_mask;
 unsigned long saved_gs, current_gs;
 TEST_CHECK(syscall(SYS_arch_prctl, ARCH_GET_GS, &saved_gs) == 0);
 for(unsigned stage = 1; stage <= 4; ++stage) {
  TEST_CHECK(!transaction_fixture(stage));
  TEST_CHECK(syscall(SYS_arch_prctl, ARCH_GET_GS, &current_gs) == 0);
  TEST_CHECK(current_gs == saved_gs);
  TEST_CHECK(*lp == saved_lp && *lc == saved_lc && lm->vmem_higher_half_mask == saved_lm);
  TEST_CHECK(g_pages == saved_p && g_pages_nr_entries == saved_c
      && g_machine_conf.vmem_higher_half_mask == saved_m);
  TEST_CHECK(root_bundle_import_host_test_source() == NULL);
  memory_object_host_test_stats_t s = memory_object_host_test_stats();
  TEST_CHECK(!s.enabled && s.metadata_live == 0 && s.pages_live == 0 && s.invalid_page_frees == 0);
  kobject_t probe;
  synchronous_release = false;
  kobject_init(&probe, KOBJECT_TYPE_MEMORY_OBJECT, restoration_release);
  kobject_put(&probe);
  TEST_CHECK(synchronous_release);
 }
 TEST_CHECK(transaction_fixture(0));
 return true;
}
