#include <integration/smoke_supervisor.h>
#include <kernel/process.h>

#include "test.h"

bool smoke_supervisor_plan_test(void) {
	uint8_t payload[1] = {0};
	zero_experimental_native_image_t image;
	TEST_CHECK(integration_smoke_supervisor_build_image(NULL, 1, &image) != 0);
	TEST_CHECK(integration_smoke_supervisor_build_image(payload, 0, &image) != 0);
	TEST_CHECK(integration_smoke_supervisor_build_image(payload,
		INTEGRATION_SMOKE_PAYLOAD_MAX_SIZE + 1, &image) != 0);
	TEST_CHECK(integration_smoke_supervisor_build_image(payload, 1, &image) == 0);
	TEST_CHECK(image.entry_point == INTEGRATION_SMOKE_CHILD_CODE_VADDR
		&& image.segment_count == 1
		&& image.segments[0].virtual_address
			== INTEGRATION_SMOKE_CHILD_CODE_VADDR
		&& image.segments[0].memory_size == ZERO_PAGE_SIZE
		&& image.segments[0].data_size == 1
		&& image.segments[0].protection
			== ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX);

	supervisor_exit_record_t record = {
		.record_size = SUPERVISOR_EXIT_RECORD_SIZE,
		.record_version = SUPERVISOR_EXIT_RECORD_VERSION,
		.reason = SUPERVISOR_EXIT_REASON_NORMAL,
		.status = 37,
	};
	int64_t status = 0;
	TEST_CHECK(integration_smoke_supervisor_exit_status(&record, &status) == 0
		&& status == 37);
	record.reason = SUPERVISOR_EXIT_REASON_USER_FAULT;
	TEST_CHECK(integration_smoke_supervisor_exit_status(&record, &status) != 0);
	spawn_result_t spawn = {
		.process_handle = 11,
		.process_identity = 12,
		.cleanup_handles = {21, 22},
		.cleanup_handle_count = 2,
		.started = true,
	};
	supervisor_runtime_spawn_result_t exported;
	TEST_CHECK(integration_smoke_supervisor_export_spawn_result(&spawn,
		&exported) == 0
		&& exported.process_handle == 11 && exported.process_identity == 12
		&& exported.started && exported.handle_count == 2
		&& exported.handles[0] == 21 && exported.handles[1] == 22);
	spawn.started = false;
	TEST_CHECK(integration_smoke_supervisor_export_spawn_result(&spawn,
		&exported) != 0);
	TEST_CHECK(integration_smoke_supervisor_close_complete(0)
		&& integration_smoke_supervisor_close_complete(-SYSCALL_EBADF)
		&& integration_smoke_supervisor_close_complete(-SYSCALL_EKEYREVOKED)
		&& !integration_smoke_supervisor_close_complete(-SYSCALL_EIO));

	process_t creator = {0};
	process_t child = {0};
	TEST_CHECK(!process_integration_smoke_child_debug_authorized(&creator,
		INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE));
	creator.integration_smoke_child_factory_authorized = true;
	TEST_CHECK(process_integration_smoke_child_debug_authorized(&creator,
		INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE));
	TEST_CHECK(!process_integration_smoke_child_debug_authorized(&creator,
		INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE + 1));
	TEST_CHECK(!process_integration_smoke_child_debug_authorized(&child,
		INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE));
	return true;
}
