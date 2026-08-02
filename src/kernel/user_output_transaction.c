#include <kernel/user_output_transaction.h>

#include <kernel/paging.h>

#include <mm/pmem.h>
#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
static user_output_transaction_test_backend_t test_backend;

void user_output_transaction_set_test_backend(
		const user_output_transaction_test_backend_t *backend) {
	test_backend = backend ? *backend
		: (user_output_transaction_test_backend_t){0};
}
#endif

int user_output_transaction_prepare(user_output_transaction_t *transaction,
		address_space_t *address_space, uintptr_t user_address, size_t size) {
	if(!transaction || !address_space || size == 0
			|| size > USER_OUTPUT_TRANSACTION_MAX_SIZE)
		return -EINVAL;
	memset(transaction, 0, sizeof(*transaction));
#ifdef ZERO_HOST_TEST
	if(test_backend.prepare)
		return test_backend.prepare(transaction, address_space, user_address, size);
#endif
	int ret = address_space_user_range_stabilize(address_space, user_address,
		size, USER_ACCESS_WRITE, &transaction->reservation);
	if(ret != 0) return ret;

	uintptr_t current = user_address;
	size_t remaining = size;
	while(remaining != 0) {
		if(transaction->page_count == USER_OUTPUT_TRANSACTION_MAX_PAGES) {
			ret = -E2BIG;
			break;
		}
		uintptr_t physical = 0;
		irq_flags_t flags = ranked_spinlock_acquire(
			&address_space->page_table_lock);
		ret = paging_translate(address_space->pgd, current, &physical);
		ranked_spinlock_release(&address_space->page_table_lock, flags);
		if(ret != 0) break;
		uint64_t pfn = physical >> MEM_4KSHIFT;
		if(pfn >= g_pages_nr_entries
				|| !(pmem_pfn_to_page(pfn)->flags & PG_BUDDY_ALLOCATED)) {
			ret = -EPERM;
			break;
		}
		size_t page_remaining = MEM_4K - (physical & MEM_4KMASK);
		size_t chunk = remaining < page_remaining ? remaining : page_remaining;
		transaction->pages[transaction->page_count++]
			= (user_output_transaction_page_t) {
				.kernel_address = vmem_higher_half(physical),
				.offset = size - remaining,
				.length = chunk,
			};
		current += chunk;
		remaining -= chunk;
	}
	if(ret != 0) {
		address_space_user_range_release(&transaction->reservation);
		memset(transaction, 0, sizeof(*transaction));
		return ret;
	}
	transaction->prepared = true;
	return 0;
}

void user_output_transaction_publish(user_output_transaction_t *transaction,
		const void *source, size_t size) {
	if(!transaction || !transaction->prepared || !source || size == 0)
		panic("user output: invalid publish");
#ifdef ZERO_HOST_TEST
	if(test_backend.publish) {
		test_backend.publish(transaction, source, size);
		return;
	}
#endif
	size_t published = 0;
	for(uint32_t i = 0; i < transaction->page_count; i++) {
		user_output_transaction_page_t *page = &transaction->pages[i];
		if(published > size || page->offset != published
				|| page->length > size - published)
			panic("user output: invalid prepared range");
		memcpy((void *)page->kernel_address,
			(const uint8_t *)source + page->offset, page->length);
		published += page->length;
	}
	if(published != size) panic("user output: incomplete publish");
}

void user_output_transaction_release(user_output_transaction_t *transaction) {
	if(!transaction) return;
#ifdef ZERO_HOST_TEST
	if(test_backend.release) {
		test_backend.release(transaction);
		memset(transaction, 0, sizeof(*transaction));
		return;
	}
#endif
	address_space_user_range_release(&transaction->reservation);
	memset(transaction, 0, sizeof(*transaction));
}
