#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include <mm/vmem.h>
#include <mm/buddy.h>

void test_get_easist_order() {
	int test_case_index = 0;

	struct {
		uintptr_t base;
		uint64_t pagecount;
		char *desc;
	} test_cases[] = {
			{0x0, 1024, "从0开始，完美对齐到order=10"},

			// 2. 非对齐起始地址
			{0x12345000, 1000, "非对齐起始地址，中等大小分配"},

			// 3. 边界情况 - 单页
			{0x10000000, 1, "单页分配测试"},

			// 4. 边界情况 - 刚好是2的幂次
			{0x20000000, 2048, "刚好是2^11页，测试最大可能order"},

			// 5. 跨越大对齐边界
			{0x3FF00000, 1024, "起始地址接近4MB边界，测试跨越边界的情况"},

			// 6. 小量非对齐分配
			{0x5678000, 17, "小量非对齐分配，测试低order的处理"},

			// 7. 大量非对齐分配
			{0xABCDEF000, 50000, "大量非对齐分配，测试order的动态调整"},

			// 8. 剩余页数刚好不满足某个order
			{0x1000000, 1023, "剩余页数刚好不满足order=10"},

			// 9. 测试多个不同order的组合
			{0x20000000, 3000, "需要多个不同order组合才能完成的分配"},

			// 10. 极端情况 - 零页
			{0x30000000, 0, "零页分配（边界情况）"},

			// 11. 测试高地址
			{0xFFFF00000000, 5000, "高地址分配测试"},

			// 12. 测试不连续的对齐点
			{0x1000000, 1536, "测试在中间需要改变order的情况"},

			// 13. 测试刚好跨越多个对齐边界
			{0x3FE00000, 2048, "测试跨越多个4MB边界的分配"},

			// 14. 测试碎片化情况
			{0x12345000, 100, "模拟内存碎片化情况的小分配"},

			// 15. 测试最大order边界
			{0x0, (1ULL << (BUDDY_MAX_ORDER + 1)), "测试超过最大order的处理"}};

	int test_case_count = sizeof(test_cases) / sizeof(test_cases[0]);

	for(test_case_index = 0; test_case_index < test_case_count;
			test_case_index++) {
		printf("test_get_easist_order: 测试用例 %d: %s\n", test_case_index,
					 test_cases[test_case_index].desc);

		uintptr_t base = test_cases[test_case_index].base;
		uint64_t pagecount = test_cases[test_case_index].pagecount;
		printf("test_get_easist_order: 基址: 0x%lx, 页数: %ld(0x%lx~0x%lx)\n", base,
					 pagecount, (uintptr_t)base, (uintptr_t)(base + pagecount * MEM_4K));

		uintptr_t current = base;
		while(pagecount) {
			int order = buddy_get_easiest_order(current, pagecount);

			if(order < 0) {
				printf("buddy_get_easiest_order: (pagecount==0)=%d\n", pagecount == 0);
				abort();
			}

			printf("order=%d, %016lx~%016lx, nleft=%ld\n", order, (uintptr_t)current,
						 (uintptr_t)(current + (MEM_4K << order)), pagecount);

			current += (MEM_4K << order);
			pagecount -= (1 << order);
		}
	}
}

int buddy_test(int argc, char **argv) {
	printf("开始执行buddy单元测试...\n");

	test_get_easist_order();
	printf("test_get_easist_order测试完成\n");

	printf("所有测试用例执行完毕\n");
	return 0;
}