#include <kernel/user_output_transaction.h>

#include <kernel/paging.h>

#include <mm/pmem.h>
#include <mm/vmem.h>

#include <kernel/panic.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
static user_output_transaction_test_backend_t test_backend;

void user_output_transaction_set_test_backend(
		const user_output_transaction_test_backend_t *backend) {
	test_backend = backend ? *backend
		: (user_output_transaction_test_backend_t){0};
}
#endif

[[noreturn]] static void user_output_transaction_misuse(const char *reason) {
#ifdef ZERO_HOST_TEST
	if(test_backend.misuse) test_backend.misuse(reason);
#endif
	panic("user output: %s", reason);
}

static void user_output_transaction_validate_prepared(
		const user_output_transaction_t *transaction) {
	if(transaction->page_count == 0
			|| transaction->page_count > USER_OUTPUT_TRANSACTION_MAX_PAGES)
		user_output_transaction_misuse("invalid prepared page count");
	size_t covered = 0;
	for(uint32_t i = 0; i < transaction->page_count; i++) {
		const user_output_transaction_page_t *page = &transaction->pages[i];
		if(page->kernel_address == 0 || page->length == 0
				|| page->offset != covered
				|| page->length > transaction->prepared_size - covered)
			user_output_transaction_misuse("invalid prepared range");
		covered += page->length;
	}
	if(covered != transaction->prepared_size)
		user_output_transaction_misuse("incomplete prepared range");
}

static void user_output_transaction_clear_failed(
		user_output_transaction_t *transaction) {
	memset(transaction, 0, sizeof(*transaction));
}

int user_output_transaction_prepare(user_output_transaction_t *transaction,
		address_space_t *address_space, uintptr_t user_address, size_t size) {
	if(!transaction) return -EINVAL;
	if(transaction->state != USER_OUTPUT_TRANSACTION_EMPTY)
		user_output_transaction_misuse("repeated prepare");
	user_output_transaction_clear_failed(transaction);
	if(!address_space || size == 0 || size > USER_OUTPUT_TRANSACTION_MAX_SIZE)
		return -EINVAL;
	transaction->prepared_size = size;
#ifdef ZERO_HOST_TEST
	if(test_backend.prepare) {
		int ret = test_backend.prepare(transaction, address_space, user_address, size);
		if(ret != 0) {
			if(test_backend.release) test_backend.release(transaction);
			user_output_transaction_clear_failed(transaction);
			return ret;
		}
		user_output_transaction_validate_prepared(transaction);
		transaction->state = USER_OUTPUT_TRANSACTION_PREPARED;
		return 0;
	}
#endif
	int ret = address_space_user_range_stabilize(address_space, user_address,
		size, USER_ACCESS_WRITE, &transaction->reservation);
	if(ret != 0) {
		user_output_transaction_clear_failed(transaction);
		return ret;
	}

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
				|| !(pmem_pfn_to_page(pfn)->flags
					& (PG_BUDDY_ALLOCATED | PG_MEMORY_OBJECT))) {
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
		user_output_transaction_clear_failed(transaction);
		return ret;
	}
	user_output_transaction_validate_prepared(transaction);
	transaction->state = USER_OUTPUT_TRANSACTION_PREPARED;
	return 0;
}

void user_output_transaction_publish(user_output_transaction_t *transaction,
		const void *source, size_t size) {
	if(!transaction || transaction->state != USER_OUTPUT_TRANSACTION_PREPARED
			|| size != transaction->prepared_size)
		user_output_transaction_misuse("invalid full publish");
	user_output_transaction_publish_span(transaction, 0, source, size);
	user_output_transaction_finalize(transaction);
}

void user_output_transaction_publish_span(user_output_transaction_t *transaction,
		size_t offset, const void *source, size_t size) {
	if(!transaction || transaction->state != USER_OUTPUT_TRANSACTION_PREPARED
			|| !source || size == 0 || offset > transaction->prepared_size
			|| size > transaction->prepared_size - offset)
		user_output_transaction_misuse("invalid publish span");
	for(size_t i = offset; i < offset + size; i++) {
		if(transaction->published_map[i / 8U] & BIT(i % 8U))
			user_output_transaction_misuse("overlapping publish span");
	}
#ifdef ZERO_HOST_TEST
	if(test_backend.publish_span) {
		test_backend.publish_span(transaction, offset, source, size);
	} else
#endif
	{
		size_t copied = 0;
		size_t end = offset + size;
		for(uint32_t i = 0; i < transaction->page_count; i++) {
			user_output_transaction_page_t *page = &transaction->pages[i];
			size_t page_end = page->offset + page->length;
			size_t copy_start = offset > page->offset ? offset : page->offset;
			size_t copy_end = end < page_end ? end : page_end;
			if(copy_start >= copy_end) continue;
			size_t chunk = copy_end - copy_start;
			memcpy((void *)(page->kernel_address + copy_start - page->offset),
				(const uint8_t *)source + copy_start - offset, chunk);
			copied += chunk;
		}
		if(copied != size)
			user_output_transaction_misuse("incomplete publish span");
	}
	for(size_t i = offset; i < offset + size; i++) {
		transaction->published_map[i / 8U] |= BIT(i % 8U);
	}
	transaction->published_size += size;
}

void user_output_transaction_finalize(user_output_transaction_t *transaction) {
	if(!transaction || transaction->state != USER_OUTPUT_TRANSACTION_PREPARED
			|| transaction->published_size == 0)
		user_output_transaction_misuse("invalid finalize");
	transaction->state = USER_OUTPUT_TRANSACTION_PUBLISHED;
#ifdef ZERO_HOST_TEST
	if(test_backend.finalize) test_backend.finalize(transaction);
#endif
}

void user_output_transaction_release(user_output_transaction_t *transaction) {
	if(!transaction) return;
	if(transaction->state == USER_OUTPUT_TRANSACTION_EMPTY) return;
	if(transaction->state == USER_OUTPUT_TRANSACTION_RELEASED)
		user_output_transaction_misuse("repeated release");
	if(transaction->state != USER_OUTPUT_TRANSACTION_PREPARED
			&& transaction->state != USER_OUTPUT_TRANSACTION_PUBLISHED)
		user_output_transaction_misuse("invalid release state");
	if(transaction->state == USER_OUTPUT_TRANSACTION_PREPARED
			&& transaction->published_size != 0)
		user_output_transaction_misuse("unfinalized publish");
#ifdef ZERO_HOST_TEST
	if(test_backend.prepare) {
		if(test_backend.release) test_backend.release(transaction);
	} else
#endif
	{
		address_space_user_range_release(&transaction->reservation);
	}
	memset(&transaction->reservation, 0, sizeof(transaction->reservation));
	memset(transaction->pages, 0, sizeof(transaction->pages));
	memset(transaction->published_map, 0, sizeof(transaction->published_map));
	transaction->page_count = 0;
	transaction->prepared_size = 0;
	transaction->published_size = 0;
	transaction->state = USER_OUTPUT_TRANSACTION_RELEASED;
}
