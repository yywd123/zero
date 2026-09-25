#include <integration/framework.h>

#include <kernel/capability.h>
#include <mm/memory_object.h>
#include <mm/memory_slice.h>
#include <kernel/panic.h>

static void test_publish_noop(void *context) {
	(void)context;
}

static int64_t test_capability_probe(void) {
	capability_table_t source;
	capability_table_t target;
	capability_table_t lineage;
	capability_table_init(&source, 2);
	capability_table_init(&target, 1);
	capability_table_init(&lineage, 3);

	memory_object_t *object;
	if(memory_object_create(MEM_4K, &object) != 0)
		panic("test: capability probe object create failed");

	const uint64_t full_rights = CAP_RIGHT_MEMORY_MAP
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE
		| CAP_RIGHT_REVOKE;
	const uint32_t full_flags = CAP_ENTRY_TRANSFERABLE
		| CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE;
	cap_handle_t original;
	if(capability_install(&source, &object->object, full_rights,
			full_flags, &original) != 0)
		panic("test: capability install failed");

	cap_handle_t duplicate;
	if(capability_duplicate(&source, original,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, &duplicate) != 0)
		panic("test: capability duplicate failed");
	cap_handle_t rejected = CAP_HANDLE_INVALID;
	if(capability_duplicate(&source, original,
			full_rights | CAP_RIGHT_MEMORY_SEAL, full_flags, &rejected) != -EPERM
			|| rejected != CAP_HANDLE_INVALID)
		panic("test: duplicate widened rights");
	if(capability_duplicate(&source, original, CAP_RIGHT_MEMORY_MAP,
			0, &rejected) != -EDQUOT || rejected != CAP_HANDLE_INVALID)
		panic("test: capability quota not enforced");

	kobject_t *lookup = NULL;
	if(capability_lookup(&source, duplicate, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_TRANSFER, &lookup) != -EPERM || lookup)
		panic("test: attenuated capability retained transfer right");

	memory_object_t *blocker;
	if(memory_object_create(MEM_4K, &blocker) != 0)
		panic("test: target quota blocker create failed");
	cap_handle_t blocker_handle;
	if(capability_install(&target, &blocker->object, CAP_RIGHT_CLOSE, 0,
			&blocker_handle) != 0)
		panic("test: target quota fill failed");

	cap_handle_t moved = CAP_HANDLE_INVALID;
	if(capability_move(&source, original, &target, full_rights,
			full_flags, &moved) != -EDQUOT || moved != CAP_HANDLE_INVALID)
		panic("test: failed move not atomic");
	if(capability_lookup(&source, original, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_TRANSFER, &lookup) != 0)
		panic("test: failed move consumed source authority");
	kobject_put(lookup);
	lookup = NULL;

	if(capability_close(&target, blocker_handle) != 0
			|| capability_move(&source, original, &target, full_rights,
				full_flags, &moved) != 0)
		panic("test: capability move failed");
	int moved_source_error = capability_lookup(&source, original,
		KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup);
	if((moved_source_error != -EBADF && moved_source_error != -ESTALE) || lookup)
		panic("test: moved source handle remained valid");
	if(capability_lookup(&target, moved, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_MEMORY_MAP, &lookup) != 0)
		panic("test: moved target handle invalid");
	kobject_put(lookup);
	lookup = NULL;

	cap_handle_t gated_source;
	if(capability_install(&source, &blocker->object, full_rights,
			full_flags, &gated_source) != 0)
		panic("test: failed to prepare capability gate source");
	capability_table_stop_accepting(&target);
	cap_handle_t gated_result = CAP_HANDLE_INVALID;
	if(capability_install(&target, &blocker->object, CAP_RIGHT_CLOSE, 0,
			&gated_result) != -EOBJCLOSED || gated_result != CAP_HANDLE_INVALID
			|| capability_derive(&source, gated_source, &target,
				full_rights, full_flags, &gated_result) != -EOBJCLOSED
			|| gated_result != CAP_HANDLE_INVALID
			|| capability_move(&source, gated_source, &target,
				full_rights, full_flags, &gated_result) != -EOBJCLOSED
			|| gated_result != CAP_HANDLE_INVALID)
		panic("test: stopped capability table accepted an install");
	if(capability_lookup(&source, gated_source, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_TRANSFER, &lookup) != 0)
		panic("test: rejected move consumed source capability");
	kobject_put(lookup);
	if(capability_close(&source, gated_source) != 0)
		panic("test: failed to release capability gate source");

	uint32_t stale_slot = cap_handle_slot(duplicate);
	uint32_t stale_generation = cap_handle_generation(duplicate);
	if(capability_close(&source, duplicate) != 0)
		panic("test: close duplicate failed");
	source.allocation_hint = stale_slot;
	cap_handle_t reused;
	if(capability_install(&source, &blocker->object, CAP_RIGHT_CLOSE, 0,
			&reused) != 0
			|| cap_handle_slot(reused) != stale_slot
			|| cap_handle_generation(reused) == stale_generation)
		panic("test: slot reuse did not advance generation");
	if(capability_lookup(&source, duplicate, KOBJECT_TYPE_MEMORY_OBJECT,
			CAP_RIGHT_CLOSE, &lookup) != -ESTALE || lookup)
		panic("test: stale handle reached reused slot");
	if(capability_close(&source, reused) != 0)
		panic("test: release reused slot failed");

	capability_table_t reserved_source;
	capability_table_t reserved_target;
	capability_table_init(&reserved_source, 1);
	capability_table_init(&reserved_target, 1);
	memory_object_t *reserved_parent;
	memory_slice_t *reserved_slice;
	if(memory_object_create(MEM_4K, &reserved_parent) != 0
			|| memory_object_commit(reserved_parent) != 0
			|| memory_slice_create(reserved_parent, 0, MEM_4K,
				MEMORY_PROT_READ, &reserved_slice) != 0)
		panic("test: reserved receive fixture create failed");
	cap_handle_t reserved_handle;
	if(capability_install(&reserved_source, &reserved_slice->object,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE,
			CAP_ENTRY_DELEGATABLE, &reserved_handle) != 0)
		panic("test: reserved receive source install failed");
	capability_batch_item_t reserved_item = {
		.source = reserved_handle,
		.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE,
		.mode = CAP_BATCH_COPY,
	};
	cap_escrow_t *reserved_escrow = NULL;
	cap_escrow_cleanup_t reserved_cleanup = {0};
	if(cap_escrow_prepare(&reserved_source, &reserved_item, 1,
			&reserved_escrow) != 0
			|| cap_escrow_publish(reserved_escrow, test_publish_noop, NULL,
				&reserved_cleanup) != 0)
		panic("test: reserved receive escrow failed");
	cap_escrow_cleanup_finish(&reserved_cleanup);
	cap_escrow_receive_cookie_t reserved_cookie;
	cap_handle_t reserved_future[CAP_BATCH_MAX_ATTACHMENTS];
	if(cap_escrow_reserve_receive(reserved_escrow, &reserved_target,
			&reserved_cookie, reserved_future) != 0
			|| reserved_target.occupied != 1)
		panic("test: reserved receive prepare failed");
	capability_table_destroy(&reserved_target);
	if(cap_escrow_validate_receive(reserved_escrow, reserved_cookie) != -ESTALE
			|| reserved_target.occupied != 0)
		panic("test: capability destroy did not abort reserved receive");
	printk("test: capability RESERVED teardown verified\n");
	reserved_cleanup = (cap_escrow_cleanup_t){0};
	cap_escrow_discard(reserved_escrow, &reserved_cleanup);
	cap_escrow_cleanup_finish(&reserved_cleanup);
	cap_escrow_put(reserved_escrow);
	capability_table_destroy(&reserved_source);
	memory_slice_destroy(reserved_slice);
	kobject_put(&reserved_parent->object);

	cap_handle_t lineage_root;
	if(capability_install(&lineage, &object->object, full_rights,
			full_flags, &lineage_root) != 0)
		panic("test: install lineage root failed");
	cap_handle_t child;
	if(capability_derive(&lineage, lineage_root, &source,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE
				| CAP_RIGHT_REVOKE,
			CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, &child) != 0)
		panic("test: derive cross-table child failed");
	cap_handle_t grandchild;
	if(capability_duplicate(&source, child,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, &grandchild) != 0)
		panic("test: derive grandchild failed");
	/* Destroying the parent table detaches entries without revoking children. */
	capability_table_destroy(&lineage);
	if(capability_install(&lineage, &object->object,
			CAP_RIGHT_CLOSE, 0, &reused) != -EOBJCLOSED
			|| capability_lookup(&lineage, lineage_root,
				KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_CLOSE, &lookup) != -EBADF
			|| lookup
			|| capability_lookup(&source, grandchild,
				KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup) != 0)
		panic("test: destroy parent table violated detach contract");
	kobject_put(lookup);
	lookup = NULL;
	if(capability_revoke(&source, child) != 0)
		panic("test: subtree revoke failed");
	int child_error = capability_lookup(&source, child,
		KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup);
	if((child_error != -EBADF && child_error != -EKEYREVOKED) || lookup)
		panic("test: subtree revoke left child authority");
	int grandchild_error = capability_lookup(&source, grandchild,
		KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup);
	if((grandchild_error != -EBADF && grandchild_error != -EKEYREVOKED)
			|| lookup)
		panic("test: subtree revoke left descendant authority");

	capability_table_t closing_table;
	capability_table_init(&closing_table, 1);
	memory_object_t *closing_object;
	if(memory_object_create(MEM_4K, &closing_object) != 0)
		panic("test: closing gate object create failed");
	cap_handle_t closing_handle;
	if(capability_install(&closing_table, &closing_object->object,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER
				| CAP_RIGHT_CLOSE,
			CAP_ENTRY_TRANSFERABLE, &closing_handle) != 0
			|| kobject_begin_close(&closing_object->object) != 0
			|| kobject_begin_close(&closing_object->object) != -EOBJCLOSED)
		panic("test: closing gate publication failed");
	cap_handle_t closing_result = CAP_HANDLE_INVALID;
	capability_table_t closing_target;
	capability_table_init(&closing_target, 1);
	if(capability_install(&closing_target, &closing_object->object,
			CAP_RIGHT_CLOSE, 0, &closing_result) != -EOBJCLOSED
			|| closing_result != CAP_HANDLE_INVALID
			|| capability_duplicate(&closing_table, closing_handle,
				CAP_RIGHT_MEMORY_MAP, 0, &closing_result) != -EOBJCLOSED
			|| closing_result != CAP_HANDLE_INVALID
			|| capability_move(&closing_table, closing_handle, &closing_target,
				CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0,
				&closing_result) != -EOBJCLOSED
			|| closing_result != CAP_HANDLE_INVALID)
		panic("test: closing object published new capability authority");
	if(capability_lookup(&closing_table, closing_handle,
			KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup) != -EOBJCLOSED
			|| lookup)
		panic("test: ordinary lookup crossed closing gate");
	if(capability_lookup_inspect(&closing_table, closing_handle,
			KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &lookup) != 0
			|| !lookup)
		panic("test: inspect lookup rejected retained closing object");
	/* Table destruction is independent of an operation reference already held. */
	capability_table_destroy(&closing_target);
	capability_table_destroy(&closing_table);
	kobject_t *destroyed_lookup = NULL;
	if(capability_lookup_inspect(&closing_table, closing_handle,
			KOBJECT_TYPE_MEMORY_OBJECT, CAP_RIGHT_MEMORY_MAP, &destroyed_lookup)
			!= -EBADF || destroyed_lookup)
		panic("test: destroyed table retained an entry");
	kobject_put(lookup);
	kobject_put(&closing_object->object);

	capability_table_destroy(&source);
	capability_table_destroy(&target);
	capability_table_destroy(&lineage);
	kobject_put(&object->object);
	kobject_put(&blocker->object);
	return 0;
}

static const integration_test_case_t tests[] = {
	{ "capability_probe", test_capability_probe, 1 },
};

const integration_test_suite_t integration_test_capability_suite = {
	.name = "capability",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
