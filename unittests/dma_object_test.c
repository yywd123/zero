#include "test.h"

#include <kernel/dma_object.h>

#define FAKE_PAGES 16U
#define FAKE_LOG_CAPACITY 16U

typedef struct fake_dma_backend {
	uint32_t pins[FAKE_PAGES];
	uint64_t unpin_log[FAKE_LOG_CAPACITY];
	uint32_t pin_attempts;
	uint32_t unpin_attempts;
	uint32_t invalid_unpins;
	int32_t fail_page;
} fake_dma_backend_t;

static void fake_reset(fake_dma_backend_t *backend, int32_t fail_page) {
	for(uint32_t i = 0; i < FAKE_PAGES; ++i) backend->pins[i] = 0;
	for(uint32_t i = 0; i < FAKE_LOG_CAPACITY; ++i)
		backend->unpin_log[i] = 0;
	backend->pin_attempts = 0;
	backend->unpin_attempts = 0;
	backend->invalid_unpins = 0;
	backend->fail_page = fail_page;
}

static int fake_pin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)direction;
	fake_dma_backend_t *backend = context;
	backend->pin_attempts++;
	if(page_index >= FAKE_PAGES) return -ERANGE;
	if((int64_t)page_index == backend->fail_page) return -EIO;
	if(backend->pins[page_index] == UINT32_MAX) return -EOVERFLOW;
	backend->pins[page_index]++;
	return 0;
}

static void fake_unpin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)direction;
	fake_dma_backend_t *backend = context;
	if(page_index >= FAKE_PAGES || backend->pins[page_index] == 0) {
		backend->invalid_unpins++;
		return;
	}
	backend->pins[page_index]--;
	backend->unpin_attempts++;
	if(backend->unpin_attempts <= FAKE_LOG_CAPACITY)
		backend->unpin_log[backend->unpin_attempts - 1U] = page_index;
}

static const dma_object_backend_t fake_ops = {
	.pin_page = fake_pin,
	.unpin_page = fake_unpin,
};

static bool dma_object_validation_test(void) {
	fake_dma_backend_t backend;
	fake_reset(&backend, -1);
	dma_object_t object;
	TEST_CHECK(dma_object_create(NULL, &fake_ops, &backend, 1, 7, 0,
		0x1000, DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(dma_object_create(&object, NULL, &backend, 1, 7, 0,
		0x1000, DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 0, 7, 0,
		0x1000, DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 1, 7, 0,
		0x1000, (dma_iova_direction_t)0) == -EINVAL);
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 1, 7, 1,
		0x1000, DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 1, 7, 0,
		0x1001, DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 1, 7,
		(UINT64_MAX & ~(DMA_OBJECT_PAGE_SIZE - 1U)) - 0x1000, 0x2000,
		DMA_IOVA_DIR_TO_DEVICE) == -EOVERFLOW);
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 1, 7, 0,
		(uint64_t)(DMA_OBJECT_MAX_PAGES + 1U) * DMA_OBJECT_PAGE_SIZE,
		DMA_IOVA_DIR_TO_DEVICE) == -E2BIG);
	TEST_CHECK(backend.pin_attempts == 0);
	return true;
}

static bool dma_object_lifetime_test(void) {
	fake_dma_backend_t backend;
	fake_reset(&backend, -1);
	dma_object_t object;
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 11, 7,
		0x2000, 0x3000, DMA_IOVA_DIR_FROM_DEVICE) == 0);
	TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_ACTIVE);
	TEST_CHECK(dma_object_page_count(&object) == 3);
	TEST_CHECK(dma_object_pinned_pages(&object) == 3);
	TEST_CHECK(dma_object_references(&object) == 1);
	for(uint32_t i = 0; i < 3; ++i)
		TEST_CHECK(dma_object_page_pin_count(&object, i) == 1);
	TEST_CHECK(backend.pins[2] == 1 && backend.pins[3] == 1
		&& backend.pins[4] == 1);

	TEST_CHECK(dma_object_get(&object) == 0);
	TEST_CHECK(dma_object_references(&object) == 2);
	TEST_CHECK(dma_object_release(&object) == 0);
	TEST_CHECK(dma_object_references(&object) == 1);
	TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_ACTIVE);
	TEST_CHECK(dma_object_pinned_pages(&object) == 3);
	TEST_CHECK(backend.unpin_attempts == 0);

	TEST_CHECK(dma_object_release(&object) == 0);
	TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_RELEASED);
	TEST_CHECK(dma_object_pinned_pages(&object) == 0);
	TEST_CHECK(dma_object_references(&object) == 0);
	TEST_CHECK(backend.pins[2] == 0 && backend.pins[3] == 0
		&& backend.pins[4] == 0);
	TEST_CHECK(backend.unpin_attempts == 3);
	TEST_CHECK(backend.unpin_log[0] == 4);
	TEST_CHECK(backend.unpin_log[1] == 3);
	TEST_CHECK(backend.unpin_log[2] == 2);
	TEST_CHECK(backend.invalid_unpins == 0);
	TEST_CHECK(dma_object_release(&object) == -EINVAL);
	TEST_CHECK(dma_object_get(&object) == -EINVAL);
	return true;
}

static bool dma_object_partial_rollback_test(void) {
	fake_dma_backend_t backend;
	fake_reset(&backend, 3);
	dma_object_t object;
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 12, 7,
		0x2000, 0x3000, DMA_IOVA_DIR_TO_DEVICE) == -EIO);
	TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_RELEASED);
	TEST_CHECK(dma_object_pinned_pages(&object) == 0);
	TEST_CHECK(dma_object_page_pin_count(&object, 0) == 0);
	TEST_CHECK(dma_object_page_pin_count(&object, 1) == 0);
	TEST_CHECK(dma_object_page_pin_count(&object, 2) == 0);
	TEST_CHECK(backend.pins[2] == 0 && backend.pins[3] == 0
		&& backend.pins[4] == 0);
	TEST_CHECK(backend.unpin_attempts == 1);
	TEST_CHECK(backend.unpin_log[0] == 2);
	TEST_CHECK(backend.invalid_unpins == 0);

	/* 第一页就失败时不能产生任何 unpin。 */
	fake_reset(&backend, 2);
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 13, 7,
		0x2000, 0x2000, DMA_IOVA_DIR_TO_DEVICE) == -EIO);
	TEST_CHECK(backend.unpin_attempts == 0);
	TEST_CHECK(backend.pins[2] == 0);
	return true;
}

static bool dma_object_quarantine_test(void) {
	fake_dma_backend_t backend;
	fake_reset(&backend, -1);
	dma_object_t object;
	TEST_CHECK(dma_object_create(&object, &fake_ops, &backend, 14, 7,
		0x1000, 0x2000, DMA_IOVA_DIR_BIDIRECTIONAL) == 0);
	TEST_CHECK(dma_object_get(&object) == 0);
	TEST_CHECK(dma_object_quarantine(&object) == 0);
	TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_QUARANTINED);
	TEST_CHECK(dma_object_get(&object) == -EPERM);
	TEST_CHECK(dma_object_release(&object) == 0);
	TEST_CHECK(dma_object_references(&object) == 1);
	TEST_CHECK(dma_object_release(&object) == -EBUSY);
	TEST_CHECK(dma_object_references(&object) == 1);
	TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_QUARANTINED);
	TEST_CHECK(dma_object_pinned_pages(&object) == 2);
	TEST_CHECK(backend.pins[1] == 1 && backend.pins[2] == 1);
	TEST_CHECK(backend.unpin_attempts == 0);
	TEST_CHECK(dma_object_quarantine(&object) == 0);
	return true;
}

static bool dma_object_shared_page_test(void) {
	fake_dma_backend_t backend;
	fake_reset(&backend, -1);
	dma_object_t first, second;
	TEST_CHECK(dma_object_create(&first, &fake_ops, &backend, 15, 7,
		0x1000, 0x1000, DMA_IOVA_DIR_TO_DEVICE) == 0);
	TEST_CHECK(dma_object_create(&second, &fake_ops, &backend, 16, 8,
		0x1000, 0x1000, DMA_IOVA_DIR_FROM_DEVICE) == 0);
	TEST_CHECK(backend.pins[1] == 2);
	TEST_CHECK(dma_object_release(&first) == 0);
	TEST_CHECK(backend.pins[1] == 1);
	TEST_CHECK(dma_object_release(&second) == 0);
	TEST_CHECK(backend.pins[1] == 0);
	return true;
}

bool dma_object_test(void) {
	return dma_object_validation_test()
		&& dma_object_lifetime_test()
		&& dma_object_partial_rollback_test()
		&& dma_object_quarantine_test()
		&& dma_object_shared_page_test();
}
