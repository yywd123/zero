#include <mm/ipcbuf.h>

#include <kernel/sched.h>
#include <kernel/cpu.h>
#include <kernel/paging.h>

#include <mm/kmalloc.h>
#include <mm/buddy.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/memutils.h>
#include <utils/list.h>
#include <utils/lock.h>

typedef struct ipcbuf_entry {
	ipcbuf_handle_t handle;
	page_t      **pages;
	size_t        nr_pages;
	size_t        size;
	uintptr_t     mapped_at;
	address_space_t *mapped_address_space;
	bool          unmapping;
	list_node_t   node;
} ipcbuf_entry_t;

GLOBAL_LIST_HEAD static list_node_t ipcbuf_list;
static ipcbuf_handle_t ipcbuf_next_handle = 1;
static ranked_spinlock_t ipcbuf_lock = RANKED_SPINLOCK_INITIALIZER(
	LOCK_RANK_MEMORY_OBJECT, "ipcbuf");

#define IPCBUF_AUTO_BASE 0x00007f0000000000ULL
#define IPCBUF_AUTO_SLOT_PAGES 16

	/* 调用者必须持有 ipcbuf_lock。 */
static ipcbuf_entry_t *ipcbuf_lookup_unlocked(ipcbuf_handle_t h) {
	if(h == IPCBUF_HANDLE_INVALID) return NULL;

	list_node_t *pos;
	list_for_each(pos, &ipcbuf_list) {
		ipcbuf_entry_t *e = container_of(pos, ipcbuf_entry_t, node);
		if(e->handle == h) return e;
	}
	return NULL;
}

static int ipcbuf_mapping_validate(address_space_t *address_space,
	uintptr_t vaddr, size_t nr_pages) {
	if(!address_space || !address_space->pgd || nr_pages == 0
			|| (vaddr & MEM_4KMASK) || nr_pages > SIZE_MAX / MEM_4K)
		return -EINVAL;
	size_t length = nr_pages * MEM_4K;
	if(!address_space_user_range_allowed(vaddr, length)) return -EFAULT;
	return 0;
}

/* 调用者必须持有 address_space->page_table_lock。 */
static void ipcbuf_do_unmap_unlocked(address_space_t *address_space,
	uintptr_t vaddr, size_t nr_pages, paging_reclaim_batch_t *reclaim) {
	for(size_t i = 0; i < nr_pages; i++)
		paging_unmap_unlocked(address_space->pgd, vaddr + i * MEM_4K,
			reclaim);
}

int ipcbuf_alloc(size_t size, ipcbuf_handle_t *out_handle) {
	if(!out_handle || size == 0 || size > SIZE_MAX - MEM_4KMASK)
		return -EINVAL;
	*out_handle = IPCBUF_HANDLE_INVALID;

	size_t nr_pages = (size + MEM_4K - 1) >> MEM_4KSHIFT;
	if(nr_pages > KMALLOC_MAX_OBJECT_SIZE / sizeof(page_t *)) return -E2BIG;

	ipcbuf_entry_t *entry = kmalloc(sizeof(*entry), 0);
	if(!entry) return -ENOMEM;

	entry->pages = kmalloc(nr_pages * sizeof(page_t *), 0);
	if(!entry->pages) {
		kfree(entry);
		return -ENOMEM;
	}

	for(size_t i = 0; i < nr_pages; i++) {
		entry->pages[i] = buddy_alloc(ZONE_NORMAL, 0);
		if(!entry->pages[i]) {
			while(i > 0) buddy_free(entry->pages[--i]);
			kfree(entry->pages);
			kfree(entry);
			return -ENOMEM;
		}
		memset((void *)vmem_higher_half_from_page(entry->pages[i]), 0, MEM_4K);
	}

	entry->nr_pages = nr_pages;
	entry->size = size;
	entry->mapped_at = 0;
	entry->mapped_address_space = NULL;
	entry->unmapping = false;
	list_init(&entry->node);

	irq_flags_t irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
	if(ipcbuf_next_handle == UINT64_MAX) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		for(size_t i = 0; i < nr_pages; i++) buddy_free(entry->pages[i]);
		kfree(entry->pages);
		kfree(entry);
		return -ENOSPC;
	}
	entry->handle = ipcbuf_next_handle++;
	list_append(&ipcbuf_list, &entry->node);
	ranked_spinlock_release(&ipcbuf_lock, irq_flags);

	*out_handle = entry->handle;
	return 0;
}

int ipcbuf_map(ipcbuf_handle_t handle, uintptr_t vaddr) {
	thread_t *thread = per_cpu->current_thread;
	process_t *process = thread ? thread->process : NULL;
	address_space_t *address_space = process ? &process->address_space : NULL;
	if(!process || !address_space->pgd) return -EPERM;

	irq_flags_t state_irq_flags = ranked_spinlock_acquire(&process->state_lock);
	if(process_state_load(process) != PROCESS_ACTIVE
			|| !address_space_try_reserve_active(address_space)) {
		ranked_spinlock_release(&process->state_lock, state_irq_flags);
		return -EPERM;
	}

	irq_flags_t irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
	ipcbuf_entry_t *entry = ipcbuf_lookup_unlocked(handle);
	if(!entry) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		address_space_release_active(address_space);
		ranked_spinlock_release(&process->state_lock, state_irq_flags);
		return -EBADF;
	}
	if(entry->mapped_address_space || entry->unmapping) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		address_space_release_active(address_space);
		ranked_spinlock_release(&process->state_lock, state_irq_flags);
		return -EBUSY;
	}
	int ret = ipcbuf_mapping_validate(address_space, vaddr, entry->nr_pages);
	if(ret != 0) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		address_space_release_active(address_space);
		ranked_spinlock_release(&process->state_lock, state_irq_flags);
		return ret;
	}
	irq_flags_t page_table_irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);

	for(size_t i = 0; i < entry->nr_pages; i++) {
		uintptr_t phys = pmem_paddr_from_page(entry->pages[i]);
		ret = paging_map_noreplace_unlocked(address_space->pgd,
				vaddr + i * MEM_4K,
				phys, PAGE_RW | PAGE_US | PAGE_NX);
		if(ret != 0) {
			size_t mapped_pages = i;
			paging_reclaim_batch_t reclaim;
			paging_reclaim_batch_init(&reclaim);
			while(i > 0) paging_unmap_unlocked(address_space->pgd,
				vaddr + (--i) * MEM_4K, &reclaim);
				ranked_spinlock_release(&address_space->page_table_lock,
					page_table_irq_flags);
			ranked_spinlock_release(&ipcbuf_lock, irq_flags);
			ranked_spinlock_release(&process->state_lock, state_irq_flags);
			for(size_t j = 0; j < mapped_pages; j++)
				paging_flush_tlb(address_space->pgd, vaddr + j * MEM_4K);
			paging_reclaim_batch_release(&reclaim);
			address_space_release_active(address_space);
			return ret;
		}
	}
	entry->mapped_address_space = address_space;
	entry->mapped_at = vaddr;
	size_t nr_pages = entry->nr_pages;
	ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
	ranked_spinlock_release(&ipcbuf_lock, irq_flags);
	ranked_spinlock_release(&process->state_lock, state_irq_flags);
	for(size_t i = 0; i < nr_pages; i++)
		paging_flush_tlb(address_space->pgd, vaddr + i * MEM_4K);
	/* 映射期间保留 active reference，由 unmap/free/teardown 释放。 */
	return 0;
}

int ipcbuf_map_auto(ipcbuf_handle_t handle, uintptr_t *out_vaddr) {
	if(!out_vaddr) return -EINVAL;
	*out_vaddr = 0;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
	ipcbuf_entry_t *entry = ipcbuf_lookup_unlocked(handle);
	if(!entry) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		return -EBADF;
	}
	if(entry->nr_pages > IPCBUF_AUTO_SLOT_PAGES) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		return -E2BIG;
	}
	ranked_spinlock_release(&ipcbuf_lock, irq_flags);
	uintptr_t slot_size = IPCBUF_AUTO_SLOT_PAGES * MEM_4K;
	if(handle > (USER_VADDR_MAX - IPCBUF_AUTO_BASE) / slot_size)
		return -ERANGE;
	uintptr_t vaddr = IPCBUF_AUTO_BASE
		+ (uintptr_t)handle * slot_size;
	int ret = ipcbuf_map(handle, vaddr);
	if(ret == 0) *out_vaddr = vaddr;
	return ret;
}

int ipcbuf_unmap(ipcbuf_handle_t handle) {
	irq_flags_t irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
	ipcbuf_entry_t *entry = ipcbuf_lookup_unlocked(handle);
	if(!entry) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		return -EBADF;
	}
	if(!entry->mapped_address_space || entry->unmapping) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		return -EINVAL;
	}
	address_space_t *address_space = entry->mapped_address_space;
	uintptr_t vaddr = entry->mapped_at;
	size_t nr_pages = entry->nr_pages;
	entry->mapped_address_space = NULL;
	entry->mapped_at = 0;
	entry->unmapping = true;
	address_space_exclude_user_return(address_space);
	irq_flags_t page_table_irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	ipcbuf_do_unmap_unlocked(address_space, vaddr, nr_pages, &reclaim);
	ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
	ranked_spinlock_release(&ipcbuf_lock, irq_flags);
	for(size_t i = 0; i < nr_pages; i++)
		paging_flush_tlb(address_space->pgd, vaddr + i * MEM_4K);
	paging_reclaim_batch_release(&reclaim);
	address_space_allow_user_return(address_space);
	address_space_release_active(address_space);
	irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
	entry->unmapping = false;
	ranked_spinlock_release(&ipcbuf_lock, irq_flags);
	return 0;
}

int ipcbuf_free(ipcbuf_handle_t handle) {
	irq_flags_t irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
	ipcbuf_entry_t *entry = ipcbuf_lookup_unlocked(handle);
	if(!entry) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		return -EBADF;
	}
	if(entry->unmapping) {
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
		return -EBUSY;
	}

	uintptr_t mapped_at = entry->mapped_at;
	size_t nr_pages = entry->nr_pages;
	page_t **pages = entry->pages;
	address_space_t *address_space = entry->mapped_address_space;
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	list_remove(&entry->node);
	if(address_space) {
		entry->unmapping = true;
		entry->mapped_address_space = NULL;
		entry->mapped_at = 0;
		address_space_exclude_user_return(address_space);
		irq_flags_t page_table_irq_flags = ranked_spinlock_acquire(
			&address_space->page_table_lock);
		ipcbuf_do_unmap_unlocked(address_space, mapped_at, nr_pages, &reclaim);
		ranked_spinlock_release(&address_space->page_table_lock, page_table_irq_flags);
	}
	ranked_spinlock_release(&ipcbuf_lock, irq_flags);
	if(address_space) {
		for(size_t i = 0; i < nr_pages; i++)
			paging_flush_tlb(address_space->pgd,
				mapped_at + i * MEM_4K);
		address_space_allow_user_return(address_space);
		address_space_release_active(address_space);
	}
	paging_reclaim_batch_release(&reclaim);

	for(size_t i = 0; i < nr_pages; i++)
		buddy_free(pages[i]);

	kfree(pages);
	kfree(entry);
	return 0;
}

void ipcbuf_detach_address_space(address_space_t *address_space) {
	if(!address_space) return;
	address_space_state_t state = address_space_state_load(address_space);
	if(state != ADDRESS_SPACE_DRAINING && state != ADDRESS_SPACE_QUIESCENT)
		panic("ipcbuf: detach requires draining address space state=%u", state);

	address_space_exclude_user_return(address_space);
	while(1) {
		ipcbuf_entry_t *entry = NULL;
		uintptr_t vaddr = 0;
		size_t nr_pages = 0;
		irq_flags_t irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
		list_node_t *node;
		list_for_each(node, &ipcbuf_list) {
			ipcbuf_entry_t *candidate = container_of(node,
				ipcbuf_entry_t, node);
			if(candidate->mapped_address_space != address_space
					|| candidate->unmapping)
				continue;
			entry = candidate;
			vaddr = entry->mapped_at;
			nr_pages = entry->nr_pages;
			entry->mapped_address_space = NULL;
			entry->mapped_at = 0;
			entry->unmapping = true;
			break;
		}
		if(!entry) {
			ranked_spinlock_release(&ipcbuf_lock, irq_flags);
			break;
		}

		irq_flags_t page_table_irq_flags = ranked_spinlock_acquire(
			&address_space->page_table_lock);
		paging_reclaim_batch_t reclaim;
		paging_reclaim_batch_init(&reclaim);
		ipcbuf_do_unmap_unlocked(address_space, vaddr, nr_pages, &reclaim);
		ranked_spinlock_release(&address_space->page_table_lock,
			page_table_irq_flags);
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);

		for(size_t i = 0; i < nr_pages; i++)
			paging_flush_tlb(address_space->pgd, vaddr + i * MEM_4K);
		paging_reclaim_batch_release(&reclaim);
		address_space_release_active(address_space);

		irq_flags = ranked_spinlock_acquire(&ipcbuf_lock);
		entry->unmapping = false;
		ranked_spinlock_release(&ipcbuf_lock, irq_flags);
	}
	address_space_allow_user_return(address_space);
}
