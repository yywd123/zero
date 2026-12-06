/*
 * Memory Object 实现 -- 用户态可操作的连续内存抽象
 *
 * 职责: 物理页分配/释放、地址空间映射/取消映射、权限管理、seal 机制
 *
 * 生命周期: create → commit → seal → map → unmap → destroy
 *   capability、mapping 和公开 operation 都以 strong reference 统一管理存活
 *   不可在 writable mapping 期间 seal NO_WRITE
 *
 * 详见 doc/learning/virtual-memory.md
 */
#include <mm/memory_object.h>
#include <mm/memory_slice.h>

#include <kernel/paging.h>
#include <kernel/futex.h>
#include <kernel/address_space_mapping.h>

#include <mm/buddy.h>
#include <mm/kmalloc.h>
#include <mm/vmem.h>

#include <kernel/panic.h>
#include <kernel/integration_test.h>
#include <utils/atomic.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
/* host allocator owner 位于 unittests；production closure 不 include libc。 */
extern void *memory_object_host_allocate(size_t size);
extern void memory_object_host_free(void *p);
static struct {
 bool enabled, seal_failure;
 memory_object_t *last_object;
 int metadata_failure, page_failure;
 memory_object_host_test_stats_t stats;
 /* 记录实际 page identity；不是对 free 调用次数的推断。 */
 page_t *allocated[MEMORY_OBJECT_MAX_PAGES];
 bool live[MEMORY_OBJECT_MAX_PAGES];
 size_t next_slot;
} host_fixture;
int memory_object_host_test_begin(int metadata_failure, int page_failure, bool seal_failure) {
 if(host_fixture.last_object || host_fixture.stats.metadata_live
     || host_fixture.stats.pages_live) return -EBUSY;
 for(size_t i = 0; i < MEMORY_OBJECT_MAX_PAGES; ++i)
  if(host_fixture.live[i]) return -EBUSY;
 host_fixture = (typeof(host_fixture)){
  .enabled = true, .metadata_failure = metadata_failure,
  .page_failure = page_failure, .seal_failure = seal_failure};
 return 0;
}
void memory_object_host_test_end(void) { host_fixture.enabled = false; }
memory_object_t *memory_object_host_test_last_object(void) { return host_fixture.last_object; }
memory_object_host_test_stats_t memory_object_host_test_stats(void) {
 memory_object_host_test_stats_t stats = host_fixture.stats;
 stats.enabled = host_fixture.enabled;
 return stats;
}
static bool host_fail(int *remaining) {
 if(*remaining < 0) return false;
 if(*remaining == 0) { *remaining = -1; return true; }
 --*remaining;
 return false;
}
#endif

static void *object_allocate(size_t size, uint8_t flags) {
#ifdef ZERO_HOST_TEST
 if(host_fixture.enabled) {
  if(host_fail(&host_fixture.metadata_failure)) return NULL;
  void *p = memory_object_host_allocate(size);
  if(p) ++host_fixture.stats.metadata_live;
  return p;
 }
#endif
 return kmalloc(size, flags);
}
static void object_free(void *p) {
#ifdef ZERO_HOST_TEST
 if(host_fixture.enabled) {
  if(p) --host_fixture.stats.metadata_live;
  memory_object_host_free(p);
  return;
 }
#endif
 kfree(p);
}
static page_t *object_page_allocate(uint8_t zone, uint8_t order) {
#ifdef ZERO_HOST_TEST
 if(host_fixture.enabled) {
  if(host_fail(&host_fixture.page_failure)) return NULL;
  size_t block = (size_t)1 << order;
  size_t i = host_fixture.next_slot;
  size_t first = 0;
  for(size_t j = 0; j < MEMORY_OBJECT_MAX_PAGES; ++j)
   if(!host_fixture.live[j]) { first = j; break; }
  if(i >= MEMORY_OBJECT_MAX_PAGES || first + block > MEMORY_OBJECT_MAX_PAGES
       || first + block > g_pages_nr_entries) return NULL;
  page_t *page = &g_pages[first];
  for(size_t j = 0; j < block; ++j) {
   host_fixture.allocated[i + j] = page + j;
   host_fixture.live[i + j] = true;
  }
  host_fixture.next_slot += block;
  host_fixture.stats.page_allocations += block;
  host_fixture.stats.pages_live += block;
  return page;
 }
#endif
 return buddy_alloc(zone, order);
}
static void object_page_free(page_t *page) {
#ifdef ZERO_HOST_TEST
 if(host_fixture.enabled) {
  for(size_t i = 0; i < host_fixture.stats.page_allocations; ++i) {
   if(host_fixture.allocated[i] != page) continue;
   if(!host_fixture.live[i]) break;
   host_fixture.live[i] = false;
   --host_fixture.stats.pages_live;
   ++host_fixture.stats.page_frees;
   return;
  }
  ++host_fixture.stats.invalid_page_frees;
  return;
 }
#endif
 buddy_free(page);
}

static const memory_object_extent_t *memory_object_extent_slot(
		const memory_object_t *object, size_t index) {
	if(index < MEMORY_OBJECT_INLINE_EXTENTS)
		return &object->inline_extents[index];
	size_t chunk_index = index - MEMORY_OBJECT_INLINE_EXTENTS;
	memory_object_extent_chunk_t *chunk = object->extent_chunks;
	while(chunk && chunk_index >= chunk->count) {
		chunk_index -= chunk->count;
		chunk = chunk->next;
	}
	if(!chunk) return NULL;
	return &chunk->extents[chunk_index];
}

static int memory_object_append_extent(memory_object_t *object, page_t *head,
		size_t first_page, uint8_t order) {
	size_t index = object->nr_extents;
	memory_object_extent_t *slot = NULL;
	if(index < MEMORY_OBJECT_INLINE_EXTENTS) {
		slot = &object->inline_extents[index];
	} else {
		memory_object_extent_chunk_t *chunk = object->extent_chunks;
		memory_object_extent_chunk_t *tail = NULL;
		while(chunk) {
			tail = chunk;
			chunk = chunk->next;
		}
		if(!tail || tail->count == tail->capacity) {
			page_t *page = object_page_allocate(ZONE_NORMAL, 0);
			if(!page) return -ENOMEM;
			memset((void *)vmem_higher_half_from_page(page), 0, MEM_4K);
			chunk = (memory_object_extent_chunk_t *)
				vmem_higher_half_from_page(page);
			chunk->capacity = (MEM_4K - sizeof(*chunk))
				/ sizeof(memory_object_extent_t);
			chunk->first_page = first_page;
			if(tail) tail->next = chunk;
			else object->extent_chunks = chunk;
		} else {
			chunk = tail;
		}
		slot = &chunk->extents[chunk->count++];
	}
	slot->head = head;
	slot->first_page = first_page;
	slot->order = order;
	object->nr_extents++;
	return 0;
}

static void memory_object_free_extents(memory_object_t *object) {
	for(size_t i = 0; i < object->nr_extents; i++) {
		const memory_object_extent_t *extent
			= memory_object_extent_slot(object, i);
		if(extent && extent->head) {
			size_t count = (size_t)1 << extent->order;
			for(size_t page = 0; page < count; page++)
				extent->head[page].flags &= ~PG_MEMORY_OBJECT;
			object_page_free(extent->head);
		}
	}
	memory_object_extent_chunk_t *chunk = object->extent_chunks;
	while(chunk) {
		memory_object_extent_chunk_t *next = chunk->next;
		page_t *page = vmem_higher_half_to_page(chunk);
		object_page_free(page);
		chunk = next;
	}
	object->extent_chunks = NULL;
	object->nr_extents = 0;
	memset(object->inline_extents, 0, sizeof(object->inline_extents));
}

static int memory_object_prepare_seals(memory_object_t *object) {
	memset(object->inline_seals, 0, sizeof(object->inline_seals));
	if(object->nr_pages <= MEMORY_OBJECT_INLINE_SEALS) return 0;
	size_t remaining = object->nr_pages - MEMORY_OBJECT_INLINE_SEALS;
	size_t first_page = MEMORY_OBJECT_INLINE_SEALS;
	memory_object_seal_chunk_t *tail = NULL;
	while(remaining) {
		page_t *page = object_page_allocate(ZONE_NORMAL, 0);
		if(!page) return -ENOMEM;
		memset((void *)vmem_higher_half_from_page(page), 0, MEM_4K);
		memory_object_seal_chunk_t *chunk =
			(memory_object_seal_chunk_t *)vmem_higher_half_from_page(page);
		chunk->first_page = first_page;
		if(tail) tail->next = chunk;
		else object->seal_chunks = chunk;
		tail = chunk;
		size_t page_count = remaining < sizeof(chunk->seals)
			? remaining : sizeof(chunk->seals);
		first_page += page_count;
		remaining -= page_count;
	}
	return 0;
}

static void memory_object_free_seals(memory_object_t *object) {
	memory_object_seal_chunk_t *chunk = object->seal_chunks;
	while(chunk) {
		memory_object_seal_chunk_t *next = chunk->next;
		page_t *page = vmem_higher_half_to_page(chunk);
		object_page_free(page);
		chunk = next;
	}
	object->seal_chunks = NULL;
	memset(object->inline_seals, 0, sizeof(object->inline_seals));
}

static const memory_object_extent_t *memory_object_extent_for_page(
		const memory_object_t *object, size_t page_index) {
	for(size_t i = 0; i < object->nr_extents; i++) {
		const memory_object_extent_t *extent
			= memory_object_extent_slot(object, i);
		if(!extent) return NULL;
		size_t count = (size_t)1 << extent->order;
		if(page_index >= extent->first_page
				&& page_index < extent->first_page + count)
			return extent;
	}
	return NULL;
}

static bool memory_object_extent_2m_at(const memory_object_extent_t *extent,
		size_t page_index, size_t end_page, uintptr_t vaddr,
		size_t first_page) {
	if(extent->order < 9) return false;
	size_t within = page_index - extent->first_page;
	size_t count = (size_t)1 << extent->order;
	if((within & 511) != 0 || within + 512 > count
			|| page_index + 512 > end_page)
		return false;
	uintptr_t page_vaddr = vaddr + (page_index - first_page) * MEM_4K;
	uintptr_t paddr = pmem_paddr_from_page(extent->head + within);
	return (page_vaddr & MEM_2MMASK) == 0 && (paddr & MEM_2MMASK) == 0;
}

page_t *memory_object_page_at(const memory_object_t *object, size_t page_index) {
	if(!object || !object->committed || page_index >= object->nr_pages)
		return NULL;
	const memory_object_extent_t *extent
		= memory_object_extent_for_page(object, page_index);
	if(!extent) return NULL;
	return extent->head + (page_index - extent->first_page);
}

uint8_t memory_object_seal_at(const memory_object_t *object, size_t page_index) {
	if(!object || page_index >= object->nr_pages) return 0;
	if(page_index < MEMORY_OBJECT_INLINE_SEALS)
		return object->inline_seals[page_index];
	memory_object_seal_chunk_t *chunk = object->seal_chunks;
	while(chunk) {
		if(page_index >= chunk->first_page
				&& page_index < chunk->first_page + sizeof(chunk->seals))
			return chunk->seals[page_index - chunk->first_page];
		chunk = chunk->next;
	}
	return 0;
}

static int memory_object_seal_set(memory_object_t *object, size_t page_index,
		uint8_t seals) {
	if(page_index < MEMORY_OBJECT_INLINE_SEALS) {
		object->inline_seals[page_index] |= seals;
		return 0;
	}
	memory_object_seal_chunk_t *chunk = object->seal_chunks;
	while(chunk) {
		if(page_index >= chunk->first_page
				&& page_index < chunk->first_page + sizeof(chunk->seals)) {
			chunk->seals[page_index - chunk->first_page] |= seals;
			return 0;
		}
		chunk = chunk->next;
	}
	return -EINVAL;
}

typedef struct memory_mapping {
	address_space_mapping_t common;
	volatile uint32_t references;
	memory_object_t *object;
	memory_slice_t *slice;
	address_space_t *address_space;
	uintptr_t vaddr;
	size_t parent_offset;
	size_t page_count;
	quota_account_t *quota_account;
	bool page_charge_held;
	uint32_t protections;
	list_node_t object_node;
} memory_mapping_t;

static int memory_mapping_unmap_common(address_space_mapping_t *common,
	address_space_mapping_unmap_mode_t mode);

static bool memory_mapping_retain(address_space_mapping_t *common) {
	memory_mapping_t *mapping = container_of(common, memory_mapping_t, common);
	uint32_t references = atomic_load(&mapping->references, ATOMIC_RELAXED);
	while(references != 0) {
		if(atomic_compare_exchange_weak(&mapping->references, &references,
				references + 1, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			return true;
	}
	return false;
}

static void memory_mapping_release(address_space_mapping_t *common) {
	memory_mapping_t *mapping = container_of(common, memory_mapping_t, common);
	if(atomic_sub_fetch(&mapping->references, 1, ATOMIC_ACQ_REL) == 0) {
		if(mapping->slice) kobject_put(&mapping->slice->object);
		if(mapping->object) kobject_put(&mapping->object->object);
		kfree(mapping);
	}
}

/*
 * strong reference 只保护内存；active_operations 还阻止 destroy 在操作
 * 已经通过 LIVE 检查后提交 CLOSING。计数和 lifecycle 的最终复核都在
 * object->lock 下完成，因此 destroy 与新操作有唯一线性化顺序。
 */
static int memory_object_begin_operation(memory_object_t *object) {
	if(!object) return -EINVAL;
	if(!kobject_try_get_live(&object->object)) return -EOBJCLOSED;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	if(atomic_load(&object->object.lifecycle, ATOMIC_ACQUIRE)
			!= KOBJECT_LIVE) {
		ranked_spinlock_release(&object->lock, irq_flags);
		kobject_put(&object->object);
		return -EOBJCLOSED;
	}
	object->active_operations++;
	ranked_spinlock_release(&object->lock, irq_flags);
	return 0;
}

static void memory_object_end_operation(memory_object_t *object) {
	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	if(object->active_operations == 0)
		panic("memory_object: operation reference underflow");
	object->active_operations--;
	ranked_spinlock_release(&object->lock, irq_flags);
	kobject_put(&object->object);
}

static memory_mapping_t *memory_object_find_mapping_unlocked(
	memory_object_t *object, memory_slice_t *slice,
	address_space_t *address_space) {
	list_node_t *node;
	list_for_each(node, &object->mappings) {
		memory_mapping_t *mapping = container_of(node, memory_mapping_t,
			object_node);
		if(mapping->slice == slice && mapping->address_space == address_space)
			return mapping;
	}
	return NULL;
}

static bool memory_object_mapping_conflicts_unlocked(memory_object_t *object,
		memory_slice_t *slice, address_space_t *address_space) {
	list_node_t *node;
	list_for_each(node, &object->mappings) {
		memory_mapping_t *mapping = container_of(node, memory_mapping_t,
			object_node);
		if(mapping->address_space != address_space) continue;
		if(!slice || !mapping->slice || mapping->slice == slice) return true;
	}
	return false;
}

static int memory_object_reserve_address_space(address_space_t *address_space) {
	if(!address_space || !address_space->owner) return -EINVAL;
	process_t *process = address_space->owner;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t state = process_state_load(process);
	bool reserved = (state == PROCESS_INERT || state == PROCESS_ACTIVE)
		&& address_space_try_reserve_operation(address_space);
	ranked_spinlock_release(&process->state_lock, irq_flags);
	return reserved ? 0 : -EPERM;
}

static void memory_object_release(kobject_t *base) {
	memory_object_t *object = container_of(base, memory_object_t, object);
#ifdef ZERO_HOST_TEST
 if(host_fixture.enabled) {
  if(host_fixture.last_object == object) host_fixture.last_object = NULL;
  ++host_fixture.stats.releases;
  host_fixture.stats.released_refs = object->object.strong_refs;
  host_fixture.stats.released_closing = object->object.lifecycle == KOBJECT_CLOSING;
 }
#endif
	if(!list_empty(&object->mappings))
		panic("memory_object: releasing an object with live mappings");
	if(object->committing)
		panic("memory_object: releasing an object while commit is active");
	if(object->active_operations)
		panic("memory_object: releasing an object with active operations");
	if(object->charged_account) {
		if(quota_account_debit(object->charged_account,
				QUOTA_COMMITTED_PAGES, object->charged_pages) != 0)
			panic("memory_object: committed page charge underflow");
		quota_account_release(object->charged_account);
		object->charged_account = NULL;
	}
	if(object->committed) {
		memory_object_free_extents(object);
		memory_object_free_seals(object);
	}
	object_free(object);
}

static int memory_object_validate_range_protections(memory_object_t *object,
	size_t offset, size_t length, uint32_t protections) {
	if(protections & ~(MEMORY_PROT_READ | MEMORY_PROT_WRITE | MEMORY_PROT_EXEC))
		return -EINVAL;
	/* x86 present user pages cannot independently deny reads. */
	if(!(protections & MEMORY_PROT_READ))
		return -EINVAL;
	if((protections & MEMORY_PROT_WRITE) && (protections & MEMORY_PROT_EXEC))
		return -EPERM;
	size_t first_page = offset >> MEM_4KSHIFT;
	size_t end_page = (offset + length) >> MEM_4KSHIFT;
	for(size_t i = first_page; i < end_page; i++) {
		if((protections & MEMORY_PROT_EXEC)
				&& !(memory_object_seal_at(object, i) & MEMORY_SEAL_EXEC_FINAL))
			return -EPERM;
		if((protections & MEMORY_PROT_WRITE)
				&& (memory_object_seal_at(object, i) & MEMORY_SEAL_NO_WRITE))
			return -EPERM;
	}
	return 0;
}

static int memory_object_map_validate(address_space_t *address_space,
	memory_object_t *object, memory_slice_t *slice, size_t parent_offset,
	size_t page_count, uintptr_t vaddr, uint32_t protections) {
	if(!address_space || !object) return -EINVAL;
	if(!address_space->pgd || !object->committed) return -EFAULT;
	if(page_count == 0 || parent_offset & MEM_4KMASK) return -EINVAL;
	size_t first_page = parent_offset >> MEM_4KSHIFT;
	if(first_page > object->nr_pages
			|| page_count > object->nr_pages - first_page)
		return -ERANGE;
	if(slice && (slice->parent != object || slice->offset != parent_offset
			|| slice->length != page_count * MEM_4K))
		return -EINVAL;
	if(slice && atomic_load(&slice->object.lifecycle, ATOMIC_ACQUIRE)
			!= KOBJECT_LIVE)
		return -EOBJCLOSED;
	if(slice && protections & ~slice->maximum_protections) return -EPERM;
	if(memory_object_mapping_conflicts_unlocked(object, slice, address_space))
		return -EBUSY;
	if(vaddr & MEM_4KMASK) return -EINVAL;
	if(page_count > SIZE_MAX >> MEM_4KSHIFT
			|| !address_space_user_range_allowed(
				vaddr, page_count * MEM_4K))
		return -EFAULT;
	return memory_object_validate_range_protections(object, parent_offset,
		page_count * MEM_4K, protections);
}

static int memory_object_seal_validate(memory_object_t *object, size_t offset,
	size_t length, uint8_t seals) {
	if(!object || !object->committed || length == 0) return -EINVAL;
	if((offset & MEM_4KMASK) || (length & MEM_4KMASK)) return -EINVAL;
	if(offset > object->nr_pages * MEM_4K
			|| length > object->nr_pages * MEM_4K - offset)
		return -ERANGE;
	if(seals & ~(MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL))
		return -EINVAL;
	list_node_t *node;
	list_for_each(node, &object->mappings) {
		memory_mapping_t *mapping = container_of(node, memory_mapping_t,
			object_node);
		size_t mapping_offset = mapping->parent_offset;
		size_t mapping_length = mapping->page_count * MEM_4K;
		if((mapping->protections & MEMORY_PROT_WRITE)
				&& offset < mapping_offset + mapping_length
				&& mapping_offset < offset + length)
			return -EBUSY;
	}
	return 0;
}

static page_entry_t memory_object_page_flags(uint32_t protections) {
	page_entry_t flags = PAGE_US;
	if(protections & MEMORY_PROT_WRITE) flags |= PAGE_RW;
	if(!(protections & MEMORY_PROT_EXEC)) flags |= PAGE_NX;
	return flags;
}

int memory_object_create(size_t size, memory_object_t **out_object) {
	if(!out_object || size == 0 || size > SIZE_MAX - MEM_4KMASK)
		return -EINVAL;
	*out_object = NULL;

	memory_object_t *object = object_allocate(sizeof(*object), 0);
	if(!object) return -ENOMEM;

	memset(object, 0, sizeof(*object));
	ranked_spinlock_init(&object->lock,
		LOCK_RANK_MEMORY_OBJECT, "memory_object");
	kobject_init(&object->object, KOBJECT_TYPE_MEMORY_OBJECT,
		memory_object_release);
	list_init(&object->mappings);
	object->size = size;
	object->nr_pages = (size + MEM_4KMASK) >> MEM_4KSHIFT;
	*out_object = object;
#ifdef ZERO_HOST_TEST
 if(host_fixture.enabled) host_fixture.last_object = object;
#endif
	return 0;
}

int memory_object_commit(memory_object_t *object) {
	int operation_ret = memory_object_begin_operation(object);
	if(operation_ret != 0) return operation_ret;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	if(object->committed) {
		ranked_spinlock_release(&object->lock, irq_flags);
		memory_object_end_operation(object);
		return -EINVAL;
	}
	if(object->committing) {
		ranked_spinlock_release(&object->lock, irq_flags);
		memory_object_end_operation(object);
		return -EBUSY;
	}
	object->committing = true;
	ranked_spinlock_release(&object->lock, irq_flags);

	if(memory_object_prepare_seals(object) != 0) {
		memory_object_free_seals(object);
		irq_flags = ranked_spinlock_acquire(&object->lock);
		object->committing = false;
		ranked_spinlock_release(&object->lock, irq_flags);
		memory_object_end_operation(object);
		return -ENOMEM;
	}

	size_t next_page = 0;
	while(next_page < object->nr_pages) {
		size_t remaining = object->nr_pages - next_page;
		(void)remaining;
		uint8_t order = 0;
#ifndef ZERO_HOST_TEST
		while(order < BUDDY_MAX_ORDER
				&& ((size_t)1 << (order + 1)) <= remaining)
			order++;
#endif
		page_t *head = NULL;
		while(1) {
			head = object_page_allocate(ZONE_NORMAL, order);
			if(head) break;
			if(order == 0) break;
			order--;
		}
		if(!head || memory_object_append_extent(object, head, next_page,
					order) != 0) {
			if(head) object_page_free(head);
			memory_object_free_extents(object);
			memory_object_free_seals(object);
			irq_flags = ranked_spinlock_acquire(&object->lock);
			object->committing = false;
			ranked_spinlock_release(&object->lock, irq_flags);
			memory_object_end_operation(object);
			return -ENOMEM;
		}
		size_t count = (size_t)1 << order;
		memset((void *)vmem_higher_half_from_page(head), 0, count * MEM_4K);
		for(size_t page = 0; page < count; page++)
			head[page].flags |= PG_MEMORY_OBJECT;
		next_page += count;
	}

	irq_flags = ranked_spinlock_acquire(&object->lock);
	object->committed = true;
	object->committing = false;
	ranked_spinlock_release(&object->lock, irq_flags);
	memory_object_end_operation(object);
	return 0;
}

int memory_object_charge_account(memory_object_t *object,
		quota_account_t *account) {
	if(!object || !account) return -EINVAL;
	if(object->charged_account) return -EBUSY;
	size_t pages = object->nr_pages;
	int ret = quota_account_charge(account, QUOTA_COMMITTED_PAGES, pages);
	if(ret != 0) return ret;
	if(!quota_account_try_get(account)) {
		(void)quota_account_debit(account, QUOTA_COMMITTED_PAGES, pages);
		return -EINVAL;
	}
	object->charged_account = account;
	object->charged_pages = pages;
	return 0;
}

int memory_object_range_acquire(memory_object_t *object, size_t offset,
		size_t length, uint32_t protections) {
	int ret = memory_object_begin_operation(object);
	if(ret != 0) return ret;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	ret = memory_object_range_validate_locked(object, offset, length,
		protections);
	ranked_spinlock_release(&object->lock, irq_flags);
	if(ret != 0) memory_object_end_operation(object);
	return ret;
}

int memory_object_range_validate_locked(memory_object_t *object, size_t offset,
		size_t length, uint32_t protections) {
	if(!object) return -EINVAL;
	int ret;
	if(length == 0 || (offset & MEM_4KMASK) || (length & MEM_4KMASK)) {
		ret = -EINVAL;
	} else if(offset > object->size || length > object->size - offset) {
		ret = -ERANGE;
	} else if(!object->committed) {
		ret = -EFAULT;
	} else {
		ret = memory_object_validate_range_protections(object, offset,
			length, protections);
	}
	return ret;
}

void memory_object_range_release(memory_object_t *object) {
	if(!object) return;
	memory_object_end_operation(object);
}

int memory_object_map_fixed(address_space_t *address_space,
	memory_object_t *object, uintptr_t vaddr, uint32_t protections) {
	if(!object) return -EINVAL;
	return memory_object_map_range_fixed(address_space, object, NULL, 0,
		object->nr_pages, vaddr, protections);
}

int memory_object_map_range_fixed(address_space_t *address_space,
		memory_object_t *object, memory_slice_t *slice,
		size_t parent_offset, size_t page_count, uintptr_t vaddr,
		uint32_t protections) {
	if(!address_space || !object || !address_space->owner) return -EINVAL;
	int operation_ret = memory_object_begin_operation(object);
	if(operation_ret != 0) return operation_ret;
	int ret = memory_object_reserve_address_space(address_space);
	if(ret != 0) {
		memory_object_end_operation(object);
		return ret;
	}
	memory_mapping_t *mapping = INTEGRATION_HOOK_ROOT_MAPPING_METADATA_FAULT()
		? NULL : kmalloc(sizeof(*mapping), 0);
	if(!mapping) {
		address_space_release_active(address_space);
		memory_object_end_operation(object);
		return -ENOMEM;
	}
	memset(mapping, 0, sizeof(*mapping));
	atomic_store(&mapping->references, 1, ATOMIC_RELAXED);
	list_init(&mapping->object_node);
	address_space_mapping_init(&mapping->common, address_space,
		memory_mapping_retain, memory_mapping_release,
		memory_mapping_unmap_common);
	process_t *process = address_space->owner;
	/* 已按 commit 记账的对象（用户记忆对象）这里不再记，避免同一批页记两次。 */
	bool charge_here = object->charged_account == NULL;
	if(charge_here) {
		ret = quota_account_charge(process->quota_account,
			QUOTA_COMMITTED_PAGES, page_count);
		if(ret != 0) {
			kfree(mapping);
			address_space_release_active(address_space);
			memory_object_end_operation(object);
			return ret;
		}
	}
	irq_flags_t state_irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t state = process_state_load(process);
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE) {
		ranked_spinlock_release(&process->state_lock, state_irq_flags);
		if(charge_here)
			quota_account_debit(process->quota_account,
				QUOTA_COMMITTED_PAGES, page_count);
		kfree(mapping);
		address_space_release_active(address_space);
		memory_object_end_operation(object);
		return -EPERM;
	}
	irq_flags_t object_irq_flags = ranked_spinlock_acquire(&object->lock);
	irq_flags_t page_table_irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	ret = memory_object_map_validate(address_space, object, slice,
		parent_offset, page_count, vaddr, protections);
	if(ret != 0) {
		ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
		ranked_spinlock_release(&object->lock, object_irq_flags);
		ranked_spinlock_release(&process->state_lock, state_irq_flags);
		if(charge_here)
			quota_account_debit(process->quota_account,
				QUOTA_COMMITTED_PAGES, page_count);
		kfree(mapping);
		address_space_release_active(address_space);
		memory_object_end_operation(object);
		return ret;
	}

	page_entry_t flags = memory_object_page_flags(protections);

	size_t first_page = parent_offset >> MEM_4KSHIFT;
	size_t end_page = first_page + page_count;
	for(size_t page = first_page; page < end_page; ) {
		const memory_object_extent_t *extent
			= memory_object_extent_for_page(object, page);
		if(!extent) {
			ret = -EFAULT;
			goto map_fail;
		}
		uintptr_t page_vaddr = vaddr + (page - first_page) * MEM_4K;
		if(memory_object_extent_2m_at(extent, page, end_page, vaddr,
				first_page)) {
			ret = paging_map_2m_noreplace_unlocked(address_space->pgd,
				page_vaddr, pmem_paddr_from_page(extent->head
					+ (page - extent->first_page)), flags);
			if(ret != 0) goto map_fail;
			INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(
				ROOT_BOOTSTRAP_PTE_INSTALLED, page_vaddr);
			page += 512;
			continue;
		}
		ret = paging_map_noreplace_unlocked(address_space->pgd, page_vaddr,
			pmem_paddr_from_page(memory_object_page_at(object, page)), flags);
		if(ret != 0) goto map_fail;
		INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(ROOT_BOOTSTRAP_PTE_INSTALLED,
			page_vaddr);
		page++;
		continue;

map_fail:
		{
			size_t mapped_pages = page - first_page;
			paging_reclaim_batch_t reclaim;
			paging_reclaim_batch_init(&reclaim);
			while(mapped_pages > 0) {
				mapped_pages--;
				paging_unmap_unlocked(address_space->pgd,
					vaddr + mapped_pages * MEM_4K, &reclaim);
			}
			ranked_spinlock_release(&address_space->page_table_lock,
				page_table_irq_flags);
			ranked_spinlock_release(&object->lock, object_irq_flags);
			ranked_spinlock_release(&process->state_lock, state_irq_flags);
			kfree(mapping);
			if(charge_here)
				quota_account_debit(process->quota_account,
					QUOTA_COMMITTED_PAGES, page_count);
			for(size_t j = 0; j < page - first_page; j++)
				paging_flush_tlb(address_space->pgd, vaddr + j * MEM_4K);
			paging_reclaim_batch_release(&reclaim);
			address_space_release_active(address_space);
			memory_object_end_operation(object);
			return ret;
		}
	}

	mapping->object = object;
	mapping->slice = slice;
	mapping->address_space = address_space;
	mapping->vaddr = vaddr;
	mapping->parent_offset = parent_offset;
	mapping->page_count = page_count;
	mapping->quota_account = charge_here ? process->quota_account : NULL;
	mapping->page_charge_held = charge_here;
	mapping->protections = protections;
	if(!kobject_try_get(&object->object))
		panic("memory_object: failed to retain mapping reference");
	if(slice && !kobject_try_get(&slice->object))
		panic("memory_object: failed to retain slice mapping reference");
	if(slice) slice->mapping_count++;
	list_append(&object->mappings, &mapping->object_node);
	address_space_mapping_publish_locked(&mapping->common);
	ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
	ranked_spinlock_release(&object->lock, object_irq_flags);
	ranked_spinlock_release(&process->state_lock, state_irq_flags);
	for(size_t i = 0; i < page_count; i++)
		paging_flush_tlb(address_space->pgd, vaddr + i * MEM_4K);
	address_space_release_active(address_space);
	memory_object_end_operation(object);
	memory_mapping_release(&mapping->common);
	return 0;
}

int memory_object_protect_in(memory_object_t *object,
	address_space_t *address_space, uint32_t protections) {
	return memory_object_protect_range_in(object, NULL, address_space,
		protections);
}

int memory_object_protect_range_in(memory_object_t *object,
		memory_slice_t *slice, address_space_t *address_space,
		uint32_t protections) {
	if(!address_space) return -EINVAL;
	int operation_ret = memory_object_begin_operation(object);
	if(operation_ret != 0) return operation_ret;
	int ret = memory_object_reserve_address_space(address_space);
	if(ret != 0) {
		memory_object_end_operation(object);
		return ret;
	}
	address_space_exclude_user_return(address_space);
	irq_flags_t object_irq_flags = ranked_spinlock_acquire(&object->lock);
	memory_mapping_t *mapping = memory_object_find_mapping_unlocked(object,
		slice, address_space);
	if(!mapping) {
		ranked_spinlock_release(&object->lock, object_irq_flags);
		address_space_allow_user_return(address_space);
		address_space_release_active(address_space);
		memory_object_end_operation(object);
		return -EINVAL;
	}
	irq_flags_t page_table_irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	if(memory_object_find_mapping_unlocked(object, slice, address_space)
			!= mapping) {
		ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
		ranked_spinlock_release(&object->lock, object_irq_flags);
		address_space_allow_user_return(address_space);
		address_space_release_active(address_space);
		memory_object_end_operation(object);
		return -EINVAL;
	}
	ret = memory_object_validate_range_protections(object,
		mapping->parent_offset, mapping->page_count * MEM_4K, protections);
	if(ret != 0) {
		ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
		ranked_spinlock_release(&object->lock, object_irq_flags);
		address_space_allow_user_return(address_space);
		address_space_release_active(address_space);
		memory_object_end_operation(object);
		return ret;
	}

	page_entry_t flags = memory_object_page_flags(protections);
	for(size_t i = 0; i < mapping->page_count; i++) {
		ret = paging_protect_unlocked(address_space->pgd,
			mapping->vaddr + i * MEM_4K, flags);
		if(ret != 0) {
			size_t affected_pages = i;
			uintptr_t mapped_vaddr = mapping->vaddr;
			page_entry_t old_flags = memory_object_page_flags(
				mapping->protections);
			while(i > 0) {
				i--;
				paging_protect_unlocked(address_space->pgd,
					mapped_vaddr + i * MEM_4K, old_flags);
			}
			ranked_spinlock_release(&address_space->page_table_lock,
				page_table_irq_flags);
			ranked_spinlock_release(&object->lock, object_irq_flags);
			for(size_t j = 0; j < affected_pages; j++)
				paging_flush_tlb(address_space->pgd,
					mapped_vaddr + j * MEM_4K);
			address_space_allow_user_return(address_space);
			address_space_release_active(address_space);
			memory_object_end_operation(object);
			return ret;
		}
	}

	mapping->protections = protections;
	uintptr_t mapped_vaddr = mapping->vaddr;
	size_t nr_pages = mapping->page_count;
	ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
	ranked_spinlock_release(&object->lock, object_irq_flags);
	for(size_t i = 0; i < nr_pages; i++)
		paging_flush_tlb(address_space->pgd,
			mapped_vaddr + i * MEM_4K);
	address_space_allow_user_return(address_space);
	address_space_release_active(address_space);
	memory_object_end_operation(object);
	return 0;
}

int memory_object_protect(memory_object_t *object, uint32_t protections) {
	if(!object) return -EINVAL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	memory_mapping_t *mapping = list_empty(&object->mappings) ? NULL
		: container_of(object->mappings.next, memory_mapping_t, object_node);
	address_space_t *address_space = mapping ? mapping->address_space : NULL;
	bool unique = mapping && mapping->object_node.next == &object->mappings;
	process_t *process = unique && address_space ? address_space->owner : NULL;
	bool retained_process = process && kobject_try_get(&process->object);
	ranked_spinlock_release(&object->lock, irq_flags);
	if(!unique || !retained_process) return -EINVAL;
	int ret = memory_object_protect_in(object, address_space, protections);
	kobject_put(&process->object);
	return ret;
}

static int memory_object_unmap_in_mode(memory_object_t *object,
	memory_slice_t *slice, address_space_t *address_space, bool flush_tlb,
	bool reserve_operation) {
	if(!address_space) return -EINVAL;
	int operation_ret = memory_object_begin_operation(object);
	if(operation_ret != 0) return operation_ret;
	if(reserve_operation) {
		int ret = memory_object_reserve_address_space(address_space);
		if(ret != 0) {
			memory_object_end_operation(object);
			return ret;
		}
		address_space_exclude_user_return(address_space);
	}
	irq_flags_t object_irq_flags = ranked_spinlock_acquire(&object->lock);
	memory_mapping_t *mapping = memory_object_find_mapping_unlocked(object,
		slice, address_space);
	if(!mapping) {
		ranked_spinlock_release(&object->lock, object_irq_flags);
		if(reserve_operation) address_space_allow_user_return(address_space);
		if(reserve_operation) address_space_release_active(address_space);
		memory_object_end_operation(object);
		return -EINVAL;
	}
	if(!memory_mapping_retain(&mapping->common))
		panic("memory_object: live mapping could not be pinned");
	irq_flags_t page_table_irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	if(memory_object_find_mapping_unlocked(object, slice, address_space)
			!= mapping) {
		ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
		ranked_spinlock_release(&object->lock, object_irq_flags);
		if(reserve_operation) address_space_allow_user_return(address_space);
		if(reserve_operation) address_space_release_active(address_space);
		memory_object_end_operation(object);
		memory_mapping_release(&mapping->common);
		return -EINVAL;
	}

	size_t first_page = mapping->parent_offset >> MEM_4KSHIFT;
	for(size_t i = 0; i < mapping->page_count; i++) {
		uintptr_t vaddr = mapping->vaddr + i * MEM_4K;
		uintptr_t expected = pmem_paddr_from_page(
			memory_object_page_at(object, first_page + i));
		uintptr_t actual;
		if(paging_translate(address_space->pgd, vaddr, &actual) != 0
				|| (actual & ~MEM_4KMASK) != expected) {
			ranked_spinlock_release(&address_space->page_table_lock,
				page_table_irq_flags);
				ranked_spinlock_release(&object->lock, object_irq_flags);
			if(reserve_operation) address_space_allow_user_return(address_space);
			if(reserve_operation) address_space_release_active(address_space);
			memory_object_end_operation(object);
			memory_mapping_release(&mapping->common);
			return -EFAULT;
		}
	}
	futex_invalidation_batch_t futex_batch;
	futex_invalidation_batch_init(&futex_batch);
	futex_address_space_invalidate_locked(address_space, mapping->vaddr,
		mapping->page_count * MEM_4K, WAIT_RESULT_UNMAPPED, &futex_batch);
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	for(size_t i = 0; i < mapping->page_count; i++)
		paging_unmap_unlocked(address_space->pgd,
			mapping->vaddr + i * MEM_4K, &reclaim);

	uintptr_t mapped_vaddr = mapping->vaddr;
	size_t nr_pages = mapping->page_count;
	memory_slice_t *mapped_slice = mapping->slice;
	/* PTE removal and both mapping indices are one page-table transaction. */
	list_remove(&mapping->object_node);
	address_space_mapping_remove_locked(&mapping->common);
	if(mapped_slice) {
		if(mapped_slice->mapping_count == 0)
			panic("memory_object: slice mapping count underflow");
		mapped_slice->mapping_count--;
	}
	ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
	ranked_spinlock_release(&object->lock, object_irq_flags);
	futex_invalidation_complete(&futex_batch);
	if(flush_tlb) {
		for(size_t i = 0; i < nr_pages; i++)
			paging_flush_tlb(address_space->pgd, mapped_vaddr + i * MEM_4K);
	}
	paging_reclaim_batch_release(&reclaim);
	if(mapping->page_charge_held
			&& quota_account_debit(mapping->quota_account,
				QUOTA_COMMITTED_PAGES, nr_pages) != 0)
		panic("memory_object: committed page charge underflow");
	if(reserve_operation) address_space_allow_user_return(address_space);
	if(reserve_operation) address_space_release_active(address_space);
	memory_object_end_operation(object);
	memory_mapping_release(&mapping->common);
	return 0;
}

int memory_object_unmap_in(memory_object_t *object,
	address_space_t *address_space) {
	return memory_object_unmap_in_mode(object, NULL, address_space, true, true);
}

int memory_object_unmap_range_in(memory_object_t *object,
		memory_slice_t *slice, address_space_t *address_space) {
	if(!slice) return -EINVAL;
	return memory_object_unmap_in_mode(object, slice, address_space, true,
		true);
}



int memory_object_unmap(memory_object_t *object) {
	if(!object) return -EINVAL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	memory_mapping_t *mapping = list_empty(&object->mappings) ? NULL
		: container_of(object->mappings.next, memory_mapping_t, object_node);
	address_space_t *address_space = mapping ? mapping->address_space : NULL;
	bool unique = mapping && mapping->object_node.next == &object->mappings;
	process_t *process = unique && address_space ? address_space->owner : NULL;
	bool retained_process = process && kobject_try_get(&process->object);
	ranked_spinlock_release(&object->lock, irq_flags);
	if(!unique || !retained_process) return -EINVAL;
	int ret = memory_object_unmap_in(object, address_space);
	kobject_put(&process->object);
	return ret;
}

static int memory_mapping_unmap_common(address_space_mapping_t *common,
		address_space_mapping_unmap_mode_t mode) {
	memory_mapping_t *mapping = container_of(common, memory_mapping_t, common);
	memory_object_t *object = mapping->object;
	memory_slice_t *slice = mapping->slice;
	if(!kobject_try_get(&object->object))
		panic("memory_object: common mapping lost object reference");
	if(slice && !kobject_try_get(&slice->object))
		panic("memory_object: common mapping lost slice reference");
	int ret = memory_object_unmap_in_mode(object, slice, common->address_space,
		mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE,
		mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE);
	if(slice) kobject_put(&slice->object);
	kobject_put(&object->object);
	if(ret == 0) return ADDRESS_SPACE_MAPPING_UNMAP_REMOVED;
	irq_flags_t flags = ranked_spinlock_acquire(
		&common->address_space->page_table_lock);
	bool removed = common->address_space_node.next == &common->address_space_node;
	ranked_spinlock_release(&common->address_space->page_table_lock, flags);
	return removed ? ADDRESS_SPACE_MAPPING_UNMAP_STALE : ret;
}

int memory_object_seal_range(memory_object_t *object, size_t offset,
	size_t length, uint8_t seals) {
	int operation_ret = memory_object_begin_operation(object);
	if(operation_ret != 0) return operation_ret;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	int ret = memory_object_seal_validate(object, offset, length, seals);
#ifdef ZERO_HOST_TEST
 /* 私有、未映射对象的 seal 正常不会失败；显式单次故障只模拟设施错误出口。 */
 if(ret == 0 && host_fixture.enabled && host_fixture.seal_failure) {
  host_fixture.seal_failure = false;
  ret = -EIO;
 }
#endif
	if(ret != 0) {
		ranked_spinlock_release(&object->lock, irq_flags);
		memory_object_end_operation(object);
		return ret;
	}
	if(seals & MEMORY_SEAL_EXEC_FINAL) seals |= MEMORY_SEAL_NO_WRITE;
	for(size_t i = offset >> MEM_4KSHIFT;
			i < (offset + length) >> MEM_4KSHIFT; i++) {
		if(memory_object_seal_set(object, i, seals) != 0)
			panic("memory_object: seal metadata missing for page %lu", i);
	}
	ranked_spinlock_release(&object->lock, irq_flags);
	memory_object_end_operation(object);
	return 0;
}

int memory_object_seal_executable(memory_object_t *object) {
	if(!object) return -EINVAL;
	return memory_object_seal_range(object, 0, object->nr_pages * MEM_4K,
		MEMORY_SEAL_EXEC_FINAL);
}

int memory_object_destroy(memory_object_t *object) {
	if(!object) return -EINVAL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&object->lock);
	bool mapped = !list_empty(&object->mappings);
	bool committing = object->committing;
	bool active = object->active_operations != 0;
	if(mapped || committing || active) {
		ranked_spinlock_release(&object->lock, irq_flags);
		return -EBUSY;
	}
	int ret = kobject_begin_close(&object->object);
	ranked_spinlock_release(&object->lock, irq_flags);
	if(ret != 0) return ret;
	kobject_put(&object->object);
	return 0;
}
