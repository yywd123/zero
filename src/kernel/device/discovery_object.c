#include <kernel/device_discovery_object.h>
#include <kernel/device_claim.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

#define DISCOVERY_CATALOG_POOL_CAPACITY 1U
#define DISCOVERY_SCAN_POOL_CAPACITY DEVICE_DISCOVERY_MAX_SCANS
#define DISCOVERY_VIEW_POOL_CAPACITY DEVICE_DISCOVERY_MAX_VIEWS

static device_discovery_catalog_object_t
	catalog_pool[DISCOVERY_CATALOG_POOL_CAPACITY];
static device_discovery_scan_object_t scan_pool[DISCOVERY_SCAN_POOL_CAPACITY];
static device_discovery_view_object_t view_pool[DISCOVERY_VIEW_POOL_CAPACITY];
static volatile uint32_t catalog_pool_used[DISCOVERY_CATALOG_POOL_CAPACITY];
static volatile uint32_t scan_pool_used[DISCOVERY_SCAN_POOL_CAPACITY];
static volatile uint32_t view_pool_used[DISCOVERY_VIEW_POOL_CAPACITY];

static void *pool_take(void *pool, size_t stride, volatile uint32_t *used,
		size_t capacity, uint8_t *out_slot) {
	for(size_t i = 0; i < capacity; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&used[i], &expected, 1,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			continue;
		void *object = (uint8_t *)pool + i * stride;
		memset(object, 0, stride);
		*out_slot = (uint8_t)i;
		return object;
	}
	return NULL;
}

static void pool_release(volatile uint32_t *used, uint8_t slot,
		size_t capacity) {
	uint32_t expected = 1;
	if(slot >= capacity || !atomic_compare_exchange_strong(&used[slot],
			&expected, 0, ATOMIC_RELEASE, ATOMIC_RELAXED))
		panic("device discovery: fixed pool release mismatch");
}

static void catalog_release(kobject_t *base) {
	device_discovery_catalog_object_t *catalog = container_of(base,
		device_discovery_catalog_object_t, object);
	capability_dependency_detach(&catalog->root_dependency);
	device_discovery_domain_kill(&catalog->domain);
	device_claim_catalog_kill(catalog);
	if(!device_discovery_domain_release(&catalog->domain))
		panic("device discovery: catalog released with live children id=%lu",
			base->debug_id);
	pool_release(catalog_pool_used, catalog->pool_slot,
		DISCOVERY_CATALOG_POOL_CAPACITY);
}

static void scan_release(kobject_t *base) {
	device_discovery_scan_object_t *scan = container_of(base,
		device_discovery_scan_object_t, object);
	if(!device_discovery_scan_close(&scan->scan))
		panic("device discovery: scan released with active operation id=%lu",
			base->debug_id);
	kobject_put(&scan->catalog->object);
	pool_release(scan_pool_used, scan->pool_slot, DISCOVERY_SCAN_POOL_CAPACITY);
}

static void view_release(kobject_t *base) {
	device_discovery_view_object_t *view = container_of(base,
		device_discovery_view_object_t, object);
	if(!device_discovery_view_close(&view->view))
		panic("device discovery: view released with active operation id=%lu",
			base->debug_id);
	kobject_put(&view->catalog->object);
	pool_release(view_pool_used, view->pool_slot, DISCOVERY_VIEW_POOL_CAPACITY);
}

int device_discovery_catalog_object_create(
		device_discovery_catalog_object_t **out_catalog) {
	if(!out_catalog) return -EINVAL;
	*out_catalog = NULL;
	uint8_t pool_slot = 0;
	device_discovery_catalog_object_t *catalog = pool_take(catalog_pool,
		sizeof(*catalog), catalog_pool_used, DISCOVERY_CATALOG_POOL_CAPACITY,
		&pool_slot);
	if(!catalog) return -ENOMEM;
	catalog->pool_slot = pool_slot;
	kobject_init(&catalog->object, KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG,
		catalog_release);
	device_discovery_domain_init(&catalog->domain);
	catalog->claims_live = true;
	capability_dependency_init(&catalog->root_dependency);
	*out_catalog = catalog;
	return 0;
}

void device_discovery_catalog_object_put(
		device_discovery_catalog_object_t *catalog) {
	if(catalog) kobject_put(&catalog->object);
}

int device_discovery_catalog_object_publish(
		device_discovery_catalog_object_t *catalog,
		const device_discovery_publication_t *publication) {
	if(!catalog || !kobject_try_get_live(&catalog->object)) return -EOBJCLOSED;
	int ret = device_discovery_publish(&catalog->domain, publication);
	device_discovery_catalog_object_put(catalog);
	return ret;
}

int device_discovery_catalog_object_publish_initial(
		device_discovery_catalog_object_t *catalog,
		const device_discovery_publication_t *publication) {
	if(!catalog || !kobject_try_get_live(&catalog->object))
		return -EOBJCLOSED;
	int ret = device_discovery_publish_initial(&catalog->domain, publication);
	device_discovery_catalog_object_put(catalog);
	return ret;
}

int device_discovery_catalog_object_publish_checked(
		device_discovery_catalog_object_t *catalog,
		const device_discovery_publication_t *publication,
		uint64_t expected_generation) {
	if(!catalog || !kobject_try_get_live(&catalog->object))
		return -EOBJCLOSED;
	int ret = device_discovery_publish_checked(&catalog->domain, publication,
		expected_generation);
	device_discovery_catalog_object_put(catalog);
	return ret;
}

int device_discovery_scan_object_create(
		device_discovery_catalog_object_t *catalog, bool include_hardware_details,
		device_discovery_scan_object_t **out_scan) {
	if(!catalog || !out_scan) return -EINVAL;
	*out_scan = NULL;
	if(!kobject_try_get(&catalog->object)) return -EOBJCLOSED;
	uint8_t pool_slot = 0;
	device_discovery_scan_object_t *scan = pool_take(scan_pool, sizeof(*scan),
		scan_pool_used, DISCOVERY_SCAN_POOL_CAPACITY, &pool_slot);
	if(!scan) {
		kobject_put(&catalog->object);
		return -ENOMEM;
	}
	scan->pool_slot = pool_slot;
	scan->catalog = catalog;
	int ret = device_discovery_scan_open(&catalog->domain,
		include_hardware_details, &scan->scan);
	if(ret != 0) {
		kobject_put(&catalog->object);
		pool_release(scan_pool_used, scan->pool_slot,
			DISCOVERY_SCAN_POOL_CAPACITY);
		return ret;
	}
	kobject_init(&scan->object, KOBJECT_TYPE_DEVICE_DISCOVERY_SCAN, scan_release);
	*out_scan = scan;
	return 0;
}

void device_discovery_scan_object_put(device_discovery_scan_object_t *scan) {
	if(scan) kobject_put(&scan->object);
}

int device_discovery_view_object_create_empty(
		device_discovery_scan_object_t *scan,
		device_discovery_view_object_t **out_view) {
	if(!scan || !out_view) return -EINVAL;
	*out_view = NULL;
	uint8_t pool_slot = 0;
	device_discovery_view_object_t *view = pool_take(view_pool, sizeof(*view),
		view_pool_used, DISCOVERY_VIEW_POOL_CAPACITY, &pool_slot);
	if(!view) return -ENOMEM;
	view->pool_slot = pool_slot;
	if(!kobject_try_get(&scan->catalog->object)) {
		pool_release(view_pool_used, view->pool_slot,
			DISCOVERY_VIEW_POOL_CAPACITY);
		return -EOBJCLOSED;
	}
	view->catalog = scan->catalog;
	kobject_init(&view->object, KOBJECT_TYPE_DEVICE_DISCOVERY_VIEW, view_release);
	*out_view = view;
	return 0;
}

int device_discovery_scan_object_fill_view(device_discovery_scan_object_t *scan,
		device_discovery_view_object_t *view) {
	if(!scan || !view || view->view.open) return -EINVAL;
	return device_discovery_scan_prepare_next(&scan->scan, &view->view);
}

int device_discovery_scan_object_finish_view(
		device_discovery_scan_object_t *scan, bool commit) {
	if(!scan) return -EINVAL;
	return device_discovery_scan_finish_next(&scan->scan, commit);
}

void device_discovery_view_object_put(device_discovery_view_object_t *view) {
	if(view) kobject_put(&view->object);
}

int device_discovery_view_object_describe(device_discovery_view_object_t *view,
		uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags) {
	if(!view) return -EINVAL;
	return device_discovery_view_describe(&view->view, cursor, buffer,
		capacity, flags);
}

int device_discovery_view_object_revalidate(
		device_discovery_view_object_t *view) {
	if(!view) return -EINVAL;
	return device_discovery_view_revalidate(&view->view);
}
