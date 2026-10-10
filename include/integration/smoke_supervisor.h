#pragma once

#include <stddef.h>
#include <stdint.h>

#include <integration/smoke_layout.h>
#include <service/experimental/spawn.h>
#include <service/experimental/supervisor_runtime.h>
#include <zero/abi.h>
#include <zero/experimental/native_image.h>

int integration_smoke_supervisor_build_image(const void *payload,
	size_t payload_length, zero_experimental_native_image_t *out_image);
int integration_smoke_supervisor_exit_status(
	const supervisor_exit_record_t *record, int64_t *out_status);
int integration_smoke_supervisor_export_spawn_result(
	const spawn_result_t *result,
	supervisor_runtime_spawn_result_t *out_result);
bool integration_smoke_supervisor_close_complete(int error);
