#include <kernel/address_space_mapping.h>

#include <kernel/address_space.h>

#include <kernel/panic.h>

void address_space_mapping_init(address_space_mapping_t *mapping,
		address_space_t *address_space, address_space_mapping_retain_t retain,
		address_space_mapping_release_t release,
		address_space_mapping_unmap_t unmap) {
	if(!mapping || !address_space || !retain || !release || !unmap)
		panic("address_space_mapping: invalid initialization");
	list_init(&mapping->address_space_node);
	mapping->address_space = address_space;
	mapping->retain = retain;
	mapping->release = release;
	mapping->unmap = unmap;
}

void address_space_mapping_publish_locked(address_space_mapping_t *mapping) {
	if(!mapping || !mapping->address_space || !mapping->retain
			|| !mapping->release || !mapping->unmap
			|| mapping->address_space_node.next != &mapping->address_space_node)
		panic("address_space_mapping: invalid publish");
	if(!mapping->retain(mapping))
		panic("address_space_mapping: failed to acquire registry reference");
	list_append(&mapping->address_space->mappings,
		&mapping->address_space_node);
}

void address_space_mapping_remove_locked(address_space_mapping_t *mapping) {
	if(!mapping || mapping->address_space_node.next == &mapping->address_space_node)
		panic("address_space_mapping: invalid remove");
	list_remove(&mapping->address_space_node);
	list_init(&mapping->address_space_node);
	mapping->release(mapping);
}

static int address_space_unmap_first_mode(address_space_t *address_space,
		address_space_mapping_unmap_mode_t mode) {
	if(!address_space) return -EINVAL;
	if(mode == ADDRESS_SPACE_MAPPING_UNMAP_QUIESCENT
			&& address_space_state_load(address_space) != ADDRESS_SPACE_QUIESCENT)
		return -EBUSY;
	for(;;) {
		irq_flags_t flags = ranked_spinlock_acquire(
			&address_space->page_table_lock);
		address_space_mapping_t *mapping = list_empty(&address_space->mappings)
			? NULL : container_of(address_space->mappings.next,
				address_space_mapping_t, address_space_node);
		if(mapping && !mapping->retain(mapping))
			panic("address_space_mapping: published mapping could not be pinned");
		ranked_spinlock_release(&address_space->page_table_lock, flags);
		if(!mapping) return -ENOENT;

		int ret = mapping->unmap(mapping, mode);
		mapping->release(mapping);
		if(ret != ADDRESS_SPACE_MAPPING_UNMAP_STALE) return ret;
	}
}

int address_space_unmap_first(address_space_t *address_space) {
	return address_space_unmap_first_mode(address_space,
		ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE);
}

int address_space_unmap_first_quiescent(address_space_t *address_space) {
	return address_space_unmap_first_mode(address_space,
		ADDRESS_SPACE_MAPPING_UNMAP_QUIESCENT);
}
