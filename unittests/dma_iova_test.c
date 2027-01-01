#include "test.h"

#include <kernel/dma_iova.h>

static bool dma_iova_core_test(void) {
	dma_iova_allocator_t allocator;
	TEST_CHECK(dma_iova_init(NULL, 0x1000, 0x5000) == -EINVAL);
	TEST_CHECK(dma_iova_init(&allocator, 0x1001, 0x5000) == -EINVAL);
	TEST_CHECK(dma_iova_init(&allocator, 0x1000, 0x1000) == -EINVAL);
	TEST_CHECK(dma_iova_init(&allocator, 0x1000, 0x5000) == 0);

	uint64_t first = 0;
	uint64_t second = 0;
	uint64_t third = 0;
	TEST_CHECK(dma_iova_allocate(&allocator, 0x2000, 0, 7,
		DMA_IOVA_DIR_TO_DEVICE, &first) == 0);
	TEST_CHECK(first == 0x1000);
	TEST_CHECK(dma_iova_allocate(&allocator, 0x1000, 0, 7,
		DMA_IOVA_DIR_FROM_DEVICE, &second) == 0);
	TEST_CHECK(second == 0x3000);
	TEST_CHECK(dma_iova_mapping_count(&allocator) == 2);

	TEST_CHECK(dma_iova_contains(&allocator, first, 0x2000, 7,
		DMA_IOVA_DIR_TO_DEVICE));
	TEST_CHECK(!dma_iova_contains(&allocator, first, 0x2000, 7,
		DMA_IOVA_DIR_FROM_DEVICE));
	TEST_CHECK(!dma_iova_contains(&allocator, first, 0x2000, 7,
		DMA_IOVA_DIR_BIDIRECTIONAL));
	TEST_CHECK(dma_iova_contains(&allocator, second, 0x1000, 7,
		DMA_IOVA_DIR_FROM_DEVICE));
	TEST_CHECK(!dma_iova_contains(&allocator, second, 0x1000, 8,
		DMA_IOVA_DIR_FROM_DEVICE));
	TEST_CHECK(!dma_iova_contains(&allocator, 0x2000, 0x1000, 7,
		DMA_IOVA_DIR_FROM_DEVICE));

	/* 重叠拒绝：剩下的 0x4000..0x5000 只能放下一个页。 */
	TEST_CHECK(dma_iova_allocate(&allocator, 0x1000, 0, 7,
		DMA_IOVA_DIR_BIDIRECTIONAL, &third) == 0);
	TEST_CHECK(third == 0x4000);
	TEST_CHECK(dma_iova_allocate(&allocator, 0x1000, 0, 7,
		DMA_IOVA_DIR_TO_DEVICE, &third) == -ENOSPC);

	/* owner generation 必须匹配；旧 generation 不能释放新映射。 */
	TEST_CHECK(dma_iova_release(&allocator, first, 0x2000, 8) == -EKEYREVOKED);
	TEST_CHECK(dma_iova_release(&allocator, first, 0x1000, 7) == -ENOENT);
	TEST_CHECK(dma_iova_release(&allocator, first, 0x2000, 7) == 0);
	TEST_CHECK(dma_iova_mapping_count(&allocator) == 2);

	/* 释放后按对齐在空洞里分配：0x2000 对齐只能落在 0x2000。 */
	TEST_CHECK(dma_iova_allocate(&allocator, 0x1000, 0x2000, 7,
		DMA_IOVA_DIR_FROM_DEVICE, &third) == 0);
	TEST_CHECK(third == 0x2000);
	TEST_CHECK(dma_iova_contains(&allocator, 0x2000, 0x1000, 7,
		DMA_IOVA_DIR_FROM_DEVICE));

	/* 方向参数和长度参数非法时 fail closed。 */
	TEST_CHECK(dma_iova_allocate(&allocator, 0x1000, 0x1800, 7,
		DMA_IOVA_DIR_TO_DEVICE, &third) == -EINVAL);
	TEST_CHECK(dma_iova_allocate(&allocator, 0x1000, 0, 7,
		(dma_iova_direction_t)99, &third) == -EINVAL);
	TEST_CHECK(dma_iova_allocate(&allocator, 0x1001, 0, 7,
		DMA_IOVA_DIR_TO_DEVICE, &third) == -EINVAL);

	TEST_CHECK(dma_iova_release(&allocator, second, 0x1000, 7) == 0);
	TEST_CHECK(dma_iova_release(&allocator, third, 0x1000, 7) == 0);
	TEST_CHECK(dma_iova_mapping_count(&allocator) == 1);
	TEST_CHECK(dma_iova_release(&allocator, 0x4000, 0x1000, 7) == 0);
	TEST_CHECK(dma_iova_mapping_count(&allocator) == 0);
	return true;
}

bool dma_iova_test(void) {
	return dma_iova_core_test();
}
