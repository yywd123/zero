#include "guest_loader.h"

#include <kernel/process.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

static void copy_image(memory_object_t *object, const void *source,
		size_t size) {
	const uint8_t *source_bytes = source;
	for(size_t offset = 0; offset < size; offset += MEM_4K) {
		size_t chunk = size - offset;
		if(chunk > MEM_4K) chunk = MEM_4K;
		memcpy((void *)vmem_higher_half_from_page(
			memory_object_page_at(object, offset >> MEM_4KSHIFT)),
			source_bytes + offset, chunk);
	}
}

static void clear_image_tail(memory_object_t *object, size_t size) {
	size_t rounded_size = object->nr_pages * MEM_4K;
	for(size_t offset = size; offset < rounded_size;) {
		size_t page_offset = offset & MEM_4KMASK;
		size_t chunk = MEM_4K - page_offset;
		if(chunk > rounded_size - offset) chunk = rounded_size - offset;
		memset((uint8_t *)vmem_higher_half_from_page(
			memory_object_page_at(object, offset >> MEM_4KSHIFT))
			+ page_offset, 0, chunk);
		offset += chunk;
	}
}

memory_object_t *integration_test_load_flat_guest_image(process_t *process,
		const void *image, size_t image_size, uintptr_t virtual_address) {
	memory_object_t *code;
	if(!process || !image || image_size == 0
			|| memory_object_create(image_size, &code) != 0
			|| memory_object_commit(code) != 0)
		panic("test: failed to commit code object");
	copy_image(code, image, image_size);
	if(memory_object_seal_executable(code) != 0
			|| memory_object_map_fixed(&process->address_space, code,
				virtual_address, MEMORY_PROT_READ | MEMORY_PROT_EXEC) != 0)
		panic("test: failed to map sealed code");
	return code;
}

memory_object_t *integration_test_map_readonly_guest_data(process_t *process,
		const void *data, size_t data_size, uintptr_t virtual_address) {
	size_t rounded_size;
	memory_object_t *object;
	if(!process || !data || data_size == 0
			|| __builtin_add_overflow(data_size, MEM_4K - 1, &rounded_size))
		panic("test: invalid readonly guest data");
	rounded_size &= ~MEM_4KMASK;
	if(rounded_size == 0
			|| memory_object_create(rounded_size, &object) != 0
			|| memory_object_commit(object) != 0)
		panic("test: failed to commit readonly guest data");
	copy_image(object, data, data_size);
	clear_image_tail(object, data_size);
	if(memory_object_seal_range(object, 0, rounded_size,
			MEMORY_SEAL_NO_WRITE) != 0
			|| memory_object_map_fixed(&process->address_space, object,
				virtual_address, MEMORY_PROT_READ) != 0)
		panic("test: failed to map sealed readonly guest data");
	return object;
}
