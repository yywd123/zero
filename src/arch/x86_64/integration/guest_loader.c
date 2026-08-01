#include "guest_loader.h"

#include <kernel/process.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>
#include <utils/debug.h>
#include <utils/memutils.h>

static void copy_image(memory_object_t *object, const void *source,
		size_t size) {
	const uint8_t *source_bytes = source;
	for(size_t offset = 0; offset < size; offset += MEM_4K) {
		size_t chunk = size - offset;
		if(chunk > MEM_4K) chunk = MEM_4K;
		memcpy((void *)vmem_higher_half_from_page(
			object->pages[offset >> MEM_4KSHIFT]), source_bytes + offset, chunk);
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
