#include <integration/smoke_supervisor.h>

#include <utils/memutils.h>
#include <zero/abi.h>

int integration_smoke_supervisor_build_image(const void *payload,
		size_t payload_length, zero_experimental_native_image_t *out_image) {
	if(!payload || !out_image || payload_length == 0
			|| payload_length > INTEGRATION_SMOKE_PAYLOAD_MAX_SIZE)
		return -1;
	size_t rounded_length;
	if(__builtin_add_overflow(payload_length, ZERO_PAGE_SIZE - 1,
			&rounded_length)) return -1;
	rounded_length &= ~(ZERO_PAGE_SIZE - 1);
	if(rounded_length == 0) return -1;
	*out_image = (zero_experimental_native_image_t) {
		.entry_point = INTEGRATION_SMOKE_CHILD_CODE_VADDR,
		.segment_count = 1,
		.segments = {{
			.virtual_address = INTEGRATION_SMOKE_CHILD_CODE_VADDR,
			.memory_size = rounded_length,
			.data_offset = 0,
			.data_size = payload_length,
			.protection = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX,
		}},
	};
	return 0;
}

int integration_smoke_supervisor_exit_status(
		const supervisor_exit_record_t *record, int64_t *out_status) {
	if(!record || !out_status
			|| record->record_size != SUPERVISOR_EXIT_RECORD_SIZE
			|| record->record_version != SUPERVISOR_EXIT_RECORD_VERSION
			|| record->reason != SUPERVISOR_EXIT_REASON_NORMAL)
		return -1;
	*out_status = record->status;
	return 0;
}

int integration_smoke_supervisor_export_spawn_result(
		const spawn_result_t *result,
		supervisor_runtime_spawn_result_t *out_result) {
	if(!result || !out_result || !result->started
			|| result->process_handle == 0 || result->process_identity == 0
			|| result->cleanup_handle_count > SUPERVISOR_RUNTIME_MAX_HANDLES)
		return -1;
	*out_result = (supervisor_runtime_spawn_result_t) {
		.process_handle = result->process_handle,
		.process_identity = result->process_identity,
		.handle_count = result->cleanup_handle_count,
		.started = true,
	};
	memcpy(out_result->handles, result->cleanup_handles,
		result->cleanup_handle_count * sizeof(out_result->handles[0]));
	return 0;
}

bool integration_smoke_supervisor_close_complete(int error) {
	return error == 0 || error == -SYSCALL_EBADF
		|| error == -SYSCALL_EKEYREVOKED;
}
