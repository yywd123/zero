#pragma once

#include <utils/list.h>

struct address_space;
typedef struct address_space address_space_t;
typedef struct address_space_mapping address_space_mapping_t;

typedef enum {
	ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE,
	ADDRESS_SPACE_MAPPING_UNMAP_QUIESCENT,
} address_space_mapping_unmap_mode_t;

typedef enum {
	ADDRESS_SPACE_MAPPING_UNMAP_REMOVED = 0,
	/* Another pinned unmapper removed the selected registry entry first. */
	ADDRESS_SPACE_MAPPING_UNMAP_STALE = 1,
} address_space_mapping_unmap_result_t;

typedef bool (*address_space_mapping_retain_t)(address_space_mapping_t *mapping);
typedef void (*address_space_mapping_release_t)(address_space_mapping_t *mapping);
typedef int (*address_space_mapping_unmap_t)(address_space_mapping_t *mapping,
	address_space_mapping_unmap_mode_t mode);

struct address_space_mapping {
	list_node_t address_space_node;
	address_space_t *address_space;
	address_space_mapping_retain_t retain;
	address_space_mapping_release_t release;
	address_space_mapping_unmap_t unmap;
};

void address_space_mapping_init(address_space_mapping_t *mapping,
	address_space_t *address_space, address_space_mapping_retain_t retain,
	address_space_mapping_release_t release,
	address_space_mapping_unmap_t unmap);
/*
 * Caller holds page_table_lock. Publication acquires the registry reference;
 * removal releases it. The removing path must already hold another reference.
 */
void address_space_mapping_publish_locked(address_space_mapping_t *mapping);
void address_space_mapping_remove_locked(address_space_mapping_t *mapping);
int address_space_unmap_first(address_space_t *address_space);
int address_space_unmap_first_quiescent(address_space_t *address_space);
