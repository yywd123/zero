#include <kernel/device_discovery_capability.h>

#include <kernel/device_claim.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_output_transaction.h>
#include <kernel/user_copy.h>
#include <kernel/panic.h>

static int lookup_typed(process_t *process, cap_handle_t handle,
		kobject_type_t type, uint64_t rights, kobject_t **out_object) {
	if(!process || !out_object) return -EINVAL;
	return capability_lookup(&process->capabilities, handle, type, rights,
		out_object);
}

#define CATALOG_ROOT_UNPUBLISHED 0U
#define CATALOG_ROOT_INSTALLING 1U
#define CATALOG_ROOT_PUBLISHED 2U

static void catalog_root_detached(void *context, int error) {
	(void)error;
	device_discovery_catalog_object_t *catalog = context;
	device_discovery_domain_kill(&catalog->domain);
	device_claim_catalog_kill(catalog);
}

static void catalog_root_published(void *context) {
	device_discovery_catalog_object_t *catalog = context;
	atomic_store(&catalog->root_install_state, CATALOG_ROOT_PUBLISHED,
		ATOMIC_RELEASE);
}

typedef struct scan_view_commit {
	device_discovery_scan_publish_t publish;
	void *publish_context;
	device_discovery_scan_commit_guard_t *guard;
	cap_handle_t view_handle;
} scan_view_commit_t;

static int scan_view_precommit(void *context) {
	scan_view_commit_t *commit = context;
	return commit->publish(commit->publish_context,
		ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM, commit->view_handle);
}

static void scan_view_postcommit(void *context) {
	scan_view_commit_t *commit = context;
	device_discovery_scan_commit_finish(commit->guard, true);
}

typedef struct scan_output_context {
	cap_handle_t *out_handle;
} scan_output_context_t;

static int publish_scan_output(void *context, int status,
		cap_handle_t view_handle) {
	scan_output_context_t *output = context;
	if(status == ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM)
		*output->out_handle = view_handle;
	return 0;
}

int device_discovery_catalog_capability_install(process_t *process,
		device_discovery_catalog_object_t *catalog, uint64_t rights,
		cap_handle_t *out_handle) {
	if(!process || !catalog || !out_handle) return -EINVAL;
	*out_handle = CAP_HANDLE_INVALID;
	if(!(rights & ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_SCAN)
			|| (rights & ~ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK))
		return -EINVAL;
	uint32_t expected = CATALOG_ROOT_UNPUBLISHED;
	if(!atomic_compare_exchange_strong(&catalog->root_install_state, &expected,
			CATALOG_ROOT_INSTALLING, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return -EALREADY;
	capability_publication_transaction_t publication;
	cap_handle_t install_handles[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t future_handles[CAP_PUBLICATION_MAX_RESERVATIONS];
	capability_publication_init(&publication);
	int ret = capability_publication_add_dependent_install(&publication,
		&process->capabilities, &catalog->object, rights, 0,
		&catalog->root_dependency, catalog_root_detached, catalog);
	if(ret == 0) ret = capability_publication_prepare(&publication,
		install_handles, future_handles);
	if(ret == 0) ret = capability_publication_commit(&publication,
		catalog_root_published, catalog);
	if(ret == 0) *out_handle = install_handles[0];
	else {
		capability_publication_abort(&publication, ret < 0 ? ret : -EIO);
		atomic_store(&catalog->root_install_state, CATALOG_ROOT_UNPUBLISHED,
			ATOMIC_RELEASE);
	}
	return ret;
}

int device_discovery_catalog_capability_scan(process_t *process,
		cap_handle_t catalog_handle, cap_handle_t *out_scan_handle) {
	if(!process || !out_scan_handle) return -EINVAL;
	*out_scan_handle = CAP_HANDLE_INVALID;
	kobject_t *base = NULL;
	uint64_t granted_rights = 0;
	int ret = capability_lookup_with_rights(&process->capabilities,
		catalog_handle, KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG,
		ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_SCAN, &base, &granted_rights);
	device_discovery_scan_object_t *scan = NULL;
	if(ret == 0) ret = device_discovery_scan_object_create(container_of(base,
		device_discovery_catalog_object_t, object),
		(granted_rights
			& ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_DESCRIBE_HARDWARE) != 0,
		&scan);
	if(ret == 0) ret = capability_install(&process->capabilities, &scan->object,
		ZERO_EXPERIMENTAL_DEVICE_SCAN_RIGHT_MASK, 0, out_scan_handle);
	if(scan) device_discovery_scan_object_put(scan);
	if(base) kobject_put(base);
	return ret;
}

int device_discovery_scan_capability_next(process_t *process,
		cap_handle_t scan_handle, cap_handle_t *out_view_handle) {
	if(!process || !out_view_handle) return -EINVAL;
	*out_view_handle = CAP_HANDLE_INVALID;
	scan_output_context_t output = { .out_handle = out_view_handle };
	return device_discovery_scan_capability_next_publish(process, scan_handle,
		publish_scan_output, &output);
}

int device_discovery_scan_capability_next_publish(process_t *process,
		cap_handle_t scan_handle, device_discovery_scan_publish_t publish,
		void *context) {
	if(!process || !publish) return -EINVAL;
	kobject_t *base = NULL;
	int ret = lookup_typed(process, scan_handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_SCAN,
		ZERO_EXPERIMENTAL_DEVICE_SCAN_RIGHT_NEXT, &base);
	device_discovery_scan_object_t *scan = ret == 0 ? container_of(base,
		device_discovery_scan_object_t, object) : NULL;
	if(ret == 0) ret = device_discovery_scan_probe_next(&scan->scan);
	if(ret != 1) {
		if(ret == ZERO_EXPERIMENTAL_DEVICE_SCAN_END)
			ret = publish(context, ZERO_EXPERIMENTAL_DEVICE_SCAN_END,
				CAP_HANDLE_INVALID);
		if(ret > 0) ret = -EIO;
		if(base) kobject_put(base);
		return ret == 0 ? ZERO_EXPERIMENTAL_DEVICE_SCAN_END : ret;
	}
	device_discovery_view_object_t *view = NULL;
	ret = device_discovery_view_object_create_empty(scan, &view);
	capability_publication_transaction_t publication = {0};
	cap_handle_t install_handles[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t future_handles[CAP_PUBLICATION_MAX_RESERVATIONS];
	if(ret == 0) {
		capability_publication_init(&publication);
		ret = capability_publication_add_install(&publication,
			&process->capabilities, &view->object,
			ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_MASK, 0);
	}
	if(ret == 0) ret = capability_publication_prepare(&publication,
		install_handles, future_handles);
	if(ret == 0) ret = device_discovery_scan_object_fill_view(scan, view);
	if(ret == 1) {
		device_discovery_scan_commit_guard_t guard = {0};
		int commit_ret = device_discovery_scan_commit_acquire(&scan->scan,
			&guard);
		if(commit_ret == 0) {
			scan_view_commit_t commit = {
				.publish = publish,
				.publish_context = context,
				.guard = &guard,
				.view_handle = install_handles[0],
			};
			commit_ret = capability_publication_commit_phased(&publication,
				scan_view_precommit, &commit, scan_view_postcommit, &commit);
			if(commit_ret != 0)
				device_discovery_scan_commit_finish(&guard, false);
			device_discovery_scan_commit_release(&guard);
		} else {
			int finish_ret = device_discovery_scan_object_finish_view(scan, false);
			if(finish_ret != 0)
				panic("device discovery: scan cursor abort failed");
		}
		if(commit_ret != 0) {
			capability_publication_abort(&publication, commit_ret);
			ret = commit_ret;
		}
	} else if(publication.state == CAP_PUBLICATION_PREPARED
			|| publication.state == CAP_PUBLICATION_BUILDING) {
		capability_publication_abort(&publication,
			ret == 0 ? -ECANCELED : ret);
		if(ret == ZERO_EXPERIMENTAL_DEVICE_SCAN_END) {
			ret = publish(context, ZERO_EXPERIMENTAL_DEVICE_SCAN_END,
				CAP_HANDLE_INVALID);
			if(ret > 0) ret = -EIO;
		}
	}
	if(ret != 1 && scan && scan->scan.next_pending)
		(void)device_discovery_scan_object_finish_view(scan, false);
	if(view) device_discovery_view_object_put(view);
	if(base) kobject_put(base);
	return ret;
}

int device_discovery_view_capability_describe(process_t *process,
		cap_handle_t view_handle, uint32_t cursor, void *buffer,
		uint32_t capacity, uint32_t flags) {
	kobject_t *base = NULL;
	int ret = lookup_typed(process, view_handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_VIEW,
		ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_DESCRIBE, &base);
	if(ret == 0) ret = device_discovery_view_object_describe(container_of(base,
		device_discovery_view_object_t, object), cursor, buffer, capacity, flags);
	if(base) kobject_put(base);
	return ret;
}

int device_discovery_view_capability_revalidate(process_t *process,
		cap_handle_t view_handle) {
	kobject_t *base = NULL;
	int ret = lookup_typed(process, view_handle,
		KOBJECT_TYPE_DEVICE_DISCOVERY_VIEW,
		ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_DESCRIBE, &base);
	if(ret == 0) ret = device_discovery_view_object_revalidate(container_of(base,
		device_discovery_view_object_t, object));
	if(base) kobject_put(base);
	return ret;
}

typedef struct scan_syscall_output {
	zero_experimental_device_scan_next_descriptor_t descriptor;
	user_output_transaction_t transaction;
} scan_syscall_output_t;

static int publish_scan_syscall_output(void *context, int status,
		cap_handle_t view_handle) {
	scan_syscall_output_t *output = context;
	output->descriptor.view_handle
		= status == ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM
		? view_handle : CAP_HANDLE_INVALID;
	if(status == ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM)
		user_output_transaction_publish(&output->transaction,
			&output->descriptor, sizeof(output->descriptor));
	return 0;
}

int64_t device_discovery_catalog_scan_syscall(process_t *process,
		cap_handle_t catalog_handle) {
	cap_handle_t scan_handle = CAP_HANDLE_INVALID;
	int ret = device_discovery_catalog_capability_scan(process, catalog_handle,
		&scan_handle);
	return ret == 0 ? (int64_t)scan_handle : ret;
}

int64_t device_discovery_scan_next_syscall(process_t *process,
		cap_handle_t scan_handle, uintptr_t user_descriptor) {
	scan_syscall_output_t output = {
	};
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor,
		&output.descriptor, sizeof(output.descriptor),
		ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(output.descriptor.view_handle != CAP_HANDLE_INVALID) return -EINVAL;
	ret = user_output_transaction_prepare(&output.transaction,
		&process->address_space, user_descriptor, sizeof(output.descriptor));
	if(ret != 0) return -EFAULT;
	ret = device_discovery_scan_capability_next_publish(process, scan_handle,
		publish_scan_syscall_output, &output);
	user_output_transaction_release(&output.transaction);
	return ret;
}

int64_t device_discovery_view_describe_syscall(process_t *process,
		cap_handle_t view_handle, uint64_t cursor, uintptr_t user_buffer,
		uint64_t capacity, uint64_t flags) {
	if(cursor > UINT32_MAX || capacity > UINT32_MAX || flags > UINT32_MAX)
		return -ERANGE;
	alignas(8) uint8_t record[
		ZERO_EXPERIMENTAL_DEVICE_DISCOVERY_RECORD_SPAN_MAX];
	uint32_t kernel_capacity = capacity > sizeof(record)
		? sizeof(record) : (uint32_t)capacity;
	void *kernel_buffer = capacity == 0 ? NULL : record;
	int ret = device_discovery_view_capability_describe(process, view_handle,
		(uint32_t)cursor, kernel_buffer, kernel_capacity, (uint32_t)flags);
	if(ret <= 0 || capacity == 0) return ret;
	if((uint32_t)ret > sizeof(record)) return -EIO;
	int copy_ret = copy_to_user((void *)user_buffer, record, (uint32_t)ret);
	return copy_ret == 0 ? ret : copy_ret;
}

int64_t device_discovery_view_revalidate_syscall(process_t *process,
		cap_handle_t view_handle) {
	return device_discovery_view_capability_revalidate(process, view_handle);
}
