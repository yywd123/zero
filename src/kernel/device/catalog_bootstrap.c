#include <kernel/device_catalog_bootstrap.h>

#include <kernel/device_discovery_capability.h>
#include <kernel/device_graph_catalog.h>

#include <kernel/panic.h>
#include <utils/memutils.h>

static device_discovery_catalog_object_t *catalog;
static process_t *authorized_process;
static device_discovery_publication_t pending[DEVICE_DISCOVERY_MAX_DEVICES];
static uint16_t pending_count;
static raw_spinlock_t bootstrap_lock;
static uint32_t bootstrap_state;

#define DEVICE_CATALOG_BOOTSTRAP_COLLECTING 0U
#define DEVICE_CATALOG_BOOTSTRAP_READY 1U
#define DEVICE_CATALOG_BOOTSTRAP_DELIVERED 2U

int device_catalog_bootstrap_publish(
		const device_discovery_publication_t *publication) {
	if(!publication) return -EINVAL;
	raw_spinlock_acquire(&bootstrap_lock);
	int ret;
	if(bootstrap_state == DEVICE_CATALOG_BOOTSTRAP_READY) {
		ret = device_discovery_catalog_object_publish(catalog, publication);
	} else if(bootstrap_state == DEVICE_CATALOG_BOOTSTRAP_DELIVERED) {
		ret = -EOBJCLOSED;
	} else if(pending_count == DEVICE_DISCOVERY_MAX_DEVICES) {
		ret = -ENOSPC;
	} else {
		pending[pending_count++] = *publication;
		ret = 0;
	}
	raw_spinlock_release(&bootstrap_lock);
	return ret;
}

int device_catalog_bootstrap_publish_graph(const device_graph_t *graph,
		size_t reserved_slots) {
	if(!graph || device_graph_validate(graph) != 0) return -EINVAL;
	size_t live_count = 0;
	for(size_t i = 0; i < graph->entity_count; i++)
		if(graph->entities[i].state == DEVICE_GRAPH_ENTITY_LIVE)
			live_count++;
	if(live_count > DEVICE_DISCOVERY_MAX_DEVICES
			|| reserved_slots > DEVICE_DISCOVERY_MAX_DEVICES
			|| live_count + reserved_slots
			> DEVICE_DISCOVERY_MAX_DEVICES)
		return -ENOSPC;
	raw_spinlock_acquire(&bootstrap_lock);
	if(bootstrap_state != DEVICE_CATALOG_BOOTSTRAP_COLLECTING
			|| pending_count + live_count + reserved_slots
			> DEVICE_DISCOVERY_MAX_DEVICES) {
		raw_spinlock_release(&bootstrap_lock);
		return bootstrap_state == DEVICE_CATALOG_BOOTSTRAP_COLLECTING
			? -ENOSPC : -EALREADY;
	}
	for(size_t i = 0; i < graph->entity_count; i++) {
		if(graph->entities[i].state != DEVICE_GRAPH_ENTITY_LIVE) continue;
		device_discovery_publication_t publication;
		int ret = device_graph_catalog_publication(graph, i, &publication);
		if(ret != 0) {
			raw_spinlock_release(&bootstrap_lock);
			return ret;
		}
		pending[pending_count++] = publication;
	}
	raw_spinlock_release(&bootstrap_lock);
	return 0;
}

int device_catalog_bootstrap_init(process_t *production_process) {
	if(!production_process) return -EINVAL;
	raw_spinlock_acquire(&bootstrap_lock);
	if(bootstrap_state != DEVICE_CATALOG_BOOTSTRAP_COLLECTING) {
		int ret = authorized_process == production_process ? 0 : -EALREADY;
		raw_spinlock_release(&bootstrap_lock);
		return ret;
	}
	if(!kobject_try_get(&production_process->object)) {
		raw_spinlock_release(&bootstrap_lock);
		return -EOBJCLOSED;
	}
	device_discovery_catalog_object_t *created = NULL;
	int ret = device_discovery_catalog_object_create(&created);
	for(uint16_t i = 0; ret == 0 && i < pending_count; i++)
		ret = device_discovery_catalog_object_publish(created, &pending[i]);
	if(ret != 0) {
		if(created) device_discovery_catalog_object_put(created);
		kobject_put(&production_process->object);
		raw_spinlock_release(&bootstrap_lock);
		return ret;
	}
	catalog = created;
	authorized_process = production_process;
	bootstrap_state = DEVICE_CATALOG_BOOTSTRAP_READY;
	raw_spinlock_release(&bootstrap_lock);
	return 0;
}

int64_t device_catalog_bootstrap_open(process_t *process) {
	raw_spinlock_acquire(&bootstrap_lock);
	if(!process || process != authorized_process) {
		raw_spinlock_release(&bootstrap_lock);
		return -EPERM;
	}
	if(!catalog) {
		raw_spinlock_release(&bootstrap_lock);
		return -ENODEV;
	}
	device_discovery_catalog_object_t *opened = catalog;
	cap_handle_t handle = CAP_HANDLE_INVALID;
	int ret = device_discovery_catalog_capability_install(process, opened,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK | CAP_RIGHT_CLOSE, &handle);
	if(ret == 0) {
		process_t *authorized = authorized_process;
		catalog = NULL;
		authorized_process = NULL;
		bootstrap_state = DEVICE_CATALOG_BOOTSTRAP_DELIVERED;
		pending_count = 0;
		memset(pending, 0, sizeof(pending));
		kobject_put(&authorized->object);
		device_discovery_catalog_object_put(opened);
	}
	raw_spinlock_release(&bootstrap_lock);
	return ret == 0 ? (int64_t)handle : ret;
}

#ifdef ZERO_HOST_TEST
void device_catalog_bootstrap_test_reset(void) {
	raw_spinlock_acquire(&bootstrap_lock);
	if(authorized_process)
		panic("device catalog bootstrap: live authorization");
	if(catalog) {
		device_discovery_catalog_object_put(catalog);
		catalog = NULL;
	}
	pending_count = 0;
	memset(pending, 0, sizeof(pending));
	bootstrap_state = DEVICE_CATALOG_BOOTSTRAP_COLLECTING;
	raw_spinlock_release(&bootstrap_lock);
}
#endif
