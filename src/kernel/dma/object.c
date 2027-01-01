#include <kernel/dma_object.h>

#include <utils/memutils.h>
#include <zero/errno.h>

static bool direction_valid(dma_iova_direction_t direction) {
	return direction == DMA_IOVA_DIR_TO_DEVICE
		|| direction == DMA_IOVA_DIR_FROM_DEVICE
		|| direction == DMA_IOVA_DIR_BIDIRECTIONAL;
}

int dma_object_create(dma_object_t *object,
		const dma_object_backend_t *backend, void *backend_context,
		uint64_t identity, uint64_t owner_generation,
		uint64_t backing_offset, uint64_t length,
		dma_iova_direction_t direction) {
	if(!object || !backend || !backend->pin_page || !backend->unpin_page)
		return -EINVAL;
	if(identity == 0 || !direction_valid(direction)) return -EINVAL;
	if(length == 0 || (length & (DMA_OBJECT_PAGE_SIZE - 1U)) != 0)
		return -EINVAL;
	if((backing_offset & (DMA_OBJECT_PAGE_SIZE - 1U)) != 0)
		return -EINVAL;
	if(backing_offset > UINT64_MAX - length) return -EOVERFLOW;
	uint64_t page_count = length / DMA_OBJECT_PAGE_SIZE;
	if(page_count > DMA_OBJECT_MAX_PAGES) return -E2BIG;

	memset(object, 0, sizeof(*object));
	object->backend = *backend;
	object->backend_context = backend_context;
	object->identity = identity;
	object->owner_generation = owner_generation;
	object->backing_offset = backing_offset;
	object->length = length;
	object->direction = direction;
	object->page_count = (uint32_t)page_count;
	object->state = DMA_OBJECT_RELEASED;

	uint64_t first_page = backing_offset / DMA_OBJECT_PAGE_SIZE;
	for(uint32_t i = 0; i < object->page_count; ++i) {
		int ret = backend->pin_page(backend_context, first_page + i,
			direction);
		if(ret != 0) {
			/* 部分 pin 失败：逆序回滚已成功的页，不能留下半 pin。 */
			for(uint32_t j = i; j > 0; --j) {
				uint32_t page = j - 1U;
				backend->unpin_page(backend_context, first_page + page,
					direction);
				object->page_pins[page] = 0;
			}
			object->pinned_pages = 0;
			return ret;
		}
		object->page_pins[i] = 1;
		object->pinned_pages++;
	}
	object->references = 1;
	object->state = DMA_OBJECT_ACTIVE;
	return 0;
}

int dma_object_get(dma_object_t *object) {
	if(!object) return -EINVAL;
	if(object->state == DMA_OBJECT_RELEASED) return -EINVAL;
	if(object->state != DMA_OBJECT_ACTIVE) return -EPERM;
	if(object->references == UINT32_MAX) return -EOVERFLOW;
	object->references++;
	return 0;
}

int dma_object_release(dma_object_t *object) {
	if(!object) return -EINVAL;
	if(object->state == DMA_OBJECT_RELEASED || object->references == 0)
		return -EINVAL;
	if(object->state == DMA_OBJECT_QUARANTINED && object->references == 1)
		return -EBUSY;
	object->references--;
	if(object->references != 0) return 0;

	/* 最后引用：只有 ACTIVE 才允许 unpin；quarantine 已在上面拒绝。 */
	uint64_t first_page = object->backing_offset / DMA_OBJECT_PAGE_SIZE;
	for(uint32_t i = object->page_count; i > 0; --i) {
		uint32_t page = i - 1U;
		while(object->page_pins[page] > 0) {
			object->backend.unpin_page(object->backend_context,
				first_page + page, object->direction);
			object->page_pins[page]--;
			object->pinned_pages--;
		}
	}
	object->state = DMA_OBJECT_RELEASED;
	return 0;
}

int dma_object_quarantine(dma_object_t *object) {
	if(!object) return -EINVAL;
	if(object->state == DMA_OBJECT_RELEASED) return -EINVAL;
	object->state = DMA_OBJECT_QUARANTINED;
	return 0;
}

dma_object_state_t dma_object_state(const dma_object_t *object) {
	return object ? object->state : DMA_OBJECT_RELEASED;
}

uint32_t dma_object_page_count(const dma_object_t *object) {
	return object ? object->page_count : 0;
}

uint32_t dma_object_pinned_pages(const dma_object_t *object) {
	return object ? object->pinned_pages : 0;
}

uint32_t dma_object_references(const dma_object_t *object) {
	return object ? object->references : 0;
}

uint16_t dma_object_page_pin_count(const dma_object_t *object,
		uint32_t page_index) {
	if(!object || page_index >= object->page_count) return 0;
	return object->page_pins[page_index];
}
