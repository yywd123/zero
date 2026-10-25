#pragma once

#include <mm/memory_object.h>

/*
 * Host-only flat fixture: seed an object that the test constructs directly,
 * without running create/commit. Test page arrays are intentionally small.
 */
static inline void memory_object_test_seed_flat(memory_object_t *object,
		page_t **pages, uint8_t *seals, size_t count) {
	if(!object || count > MEMORY_OBJECT_INLINE_EXTENTS
			|| count > MEMORY_OBJECT_INLINE_SEALS)
		return;
	object->committed = true;
	object->nr_pages = count;
	object->nr_extents = count;
	for(size_t i = 0; i < count; i++) {
		object->inline_extents[i].head = pages ? pages[i] : NULL;
		object->inline_extents[i].first_page = i;
		object->inline_extents[i].order = 0;
		object->inline_seals[i] = seals ? seals[i] : 0;
	}
}
