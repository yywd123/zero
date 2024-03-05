#include <zero/mm/page_allocator.hpp>

#define MAGIC_ALLOCATED (0x0d00)
#define MAGIC_ALLOCATED_PAGES (0xabcd)
#define MAGIC_RELEASED (0x0721)

typedef struct {
	uint16_t offset;
	uint16_t refCount;
} __packed AllocBlock;

typedef struct AllocNode {
	AllocBlock *blocks[31];
	struct AllocNode *next;
} __packed AllocNode;

typedef struct {
	uint16_t magic;
	uint16_t size;
} __packed AllocInfo;

static AllocNode kAllocNode;
static AllocNode *currentRootNode;

static AllocBlock *createBlock() {
	AllocBlock *block = (AllocBlock *)Memory::PageAllocator::alloc4KPages(16);
	__builtin_memset(block, 0, 0x10000);
	block->offset = sizeof(AllocBlock);
	return block;
}

static AllocInfo *mergeAllocInfo(AllocBlock *block) {
	AllocInfo *prevReleased = nullptr;
	AllocInfo *current = (AllocInfo *)((uintptr_t)block + sizeof(AllocBlock));

	while(current->magic == MAGIC_ALLOCATED || current->magic == MAGIC_RELEASED) {
		if(current->magic == MAGIC_ALLOCATED) {
			prevReleased = nullptr;
			goto next;
		}

		if(prevReleased == nullptr) {
			prevReleased = current;
			goto next;
		}

		prevReleased->size += current->size + sizeof(AllocInfo);
		current->magic = 0;
	next:
		current = (AllocInfo *)((uintptr_t)current + current->size + sizeof(AllocInfo));
	}

	return current;
}

namespace zero::Memory::KAlloc {

void initialize() {
	kAllocNode.blocks[0] = createBlock();
	currentRootNode = &kAllocNode;
}

}	 // namespace zero::Memory::KAlloc

extern "C" {

void *malloc(size_t size) {
	if(unlikely(size == 0)) return nullptr;

	if(unlikely(size > 0xfff8)) {
		uint32_t pageCount = ALIGN_4KPAGE(size + sizeof(AllocInfo));
		AllocInfo *p = (AllocInfo *)Memory::PageAllocator::alloc4KPages(pageCount);
		p->magic = MAGIC_ALLOCATED_PAGES;
		p->size = pageCount;
		return (void *)++p;
	}

	AllocNode *node = currentRootNode;

	while(node) {
		_iter(31) {
			if(node->blocks[i] == nullptr) continue;
			if(0x10000u - node->blocks[i]->offset < size + sizeof(AllocBlock)) continue;

			AllocInfo *p = (AllocInfo *)((uintptr_t)node->blocks[i] + node->blocks[i]->offset);
			node->blocks[i]->offset += size + sizeof(AllocBlock);
			node->blocks[i]->offset = (node->blocks[i]->offset + 3) & ~0b11;
			p->magic = MAGIC_ALLOCATED;
			p->size = size;
			++node->blocks[i]->refCount;
			return (void *)++p;
		}
		node = node->next;
	}

	return nullptr;
}

void free(void *p) {
	if(p == nullptr) return;
	if(((AllocInfo *)p - 1)->magic == MAGIC_ALLOCATED_PAGES) {
		((AllocInfo *)p - 1)->magic = 0;
		Memory::PageAllocator::freePages(p, ((AllocInfo *)p - 1)->size);
		return;
	}

	uintptr_t address = (uintptr_t)p;
	AllocNode *node = currentRootNode;

	while(node) {
		_iter(31) {
			if(node->blocks[i] == nullptr) continue;
			if(address < (uintptr_t)node->blocks[i] || address > (uintptr_t)node->blocks[i] + 0x10000) continue;

			AllocInfo *p1 = (AllocInfo *)p;
			--p1;
			if(p1->magic != MAGIC_ALLOCATED) return;
			p1->magic = MAGIC_RELEASED;
			--node->blocks[i]->refCount;

			p1 = mergeAllocInfo(node->blocks[i]);

			if(p1->magic == MAGIC_RELEASED && (uintptr_t)p1 + p1->size + sizeof(AllocInfo) == node->blocks[i]->offset) {
				node->blocks[i]->offset = (uintptr_t)p1 - (uintptr_t)node->blocks[i];
			}

			if(node->blocks[i]->refCount == 0) {
				node->blocks[i]->offset = sizeof(AllocBlock);
			}
			return;
		}
		node = node->next;
	}
}
}

void operator delete(void *p) noexcept {
	free(p);
}

void operator delete[](void *p) noexcept {
	free(p);
}

void *operator new(std::size_t size) noexcept(false) {
	return malloc(size);
}

void *operator new[](std::size_t size) noexcept(false) {
	return malloc(size);
}

void *operator new(std::size_t size, const std::nothrow_t &tag) noexcept {
	return malloc(size);
}

void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept {
	return malloc(size);
}

void operator delete(void *p, std::size_t size) noexcept {
	free(p);
}

void operator delete[](void *p, std::size_t size) noexcept {
	free(p);
}