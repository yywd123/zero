#include <kernel/root_report.h>

#include <mm/vmem.h>
#include <zero/errno.h>

#include <stdbool.h>

static memory_object_t *bound_object;
static size_t bound_capacity;
static bool bound;

int root_report_bind(memory_object_t *object, size_t capacity) {
	if(!object || capacity < 9 || (capacity & (MEM_4K - 1)))
		return -EINVAL;
	if(bound) return -EEXIST;
	bound_object = object;
	bound_capacity = capacity;
	bound = true;
	return 0;
}

static const uint8_t *text_page(size_t page_index) {
	page_t *page = memory_object_page_at(bound_object, page_index);
	if(!page) return NULL;
	return (const uint8_t *)vmem_higher_half_from_page(page);
}

size_t root_report_size(void) {
	if(!bound || bound_capacity < 9) return 0;
	const uint8_t *base = text_page(0);
	if(!base) return 0;
	uint64_t size = __atomic_load_n((const uint64_t *)base, __ATOMIC_ACQUIRE);
	/* Kernel 只校验这一条：非零且不越过容量。内容本身不归它解释。 */
	if(size == 0 || size > bound_capacity - 8) return 0;
	return (size_t)size;
}

size_t root_report_read(size_t offset, void *out, size_t length) {
	size_t size = root_report_size();
	if(!out || offset >= size || length == 0) return 0;
	if(length > size - offset) length = size - offset;
	uint8_t *destination = out;
	size_t done = 0;
	while(done < length) {
		size_t position = 8 + offset + done;
		const uint8_t *page = text_page(position / MEM_4K);
		if(!page) return done;
		size_t in_page = position % MEM_4K;
		size_t chunk = MEM_4K - in_page;
		if(chunk > length - done) chunk = length - done;
		/* fatal 路径用 -mgeneral-regs-only 编译，逐个字节搬，不借 libc。 */
		for(size_t index = 0; index < chunk; ++index)
			destination[done + index] = page[in_page + index];
		done += chunk;
	}
	return done;
}
