#pragma once

#include <stddef.h>
#include <stdint.h>

#include <service/experimental/spawn.h>
#include <service/experimental/supervisor_runtime.h>
#include <zero/abi.h>
#include <zero/experimental/native_image.h>

#define INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE UINT64_C(0x534d4f4b45434844)
#define INTEGRATION_SMOKE_DOMAIN_HANDLE UINT64_C(0x100000001)
#define INTEGRATION_SMOKE_SUPERVISOR_PAYLOAD_VADDR UINT64_C(0x600000)
#define INTEGRATION_SMOKE_CHILD_CODE_VADDR UINT64_C(0x400000)
#define INTEGRATION_SMOKE_CHILD_BOOTSTRAP_VADDR UINT64_C(0x680000)
#define INTEGRATION_SMOKE_LOADER_STAGING_VADDR UINT64_C(0x700000)
#define INTEGRATION_SMOKE_PAYLOAD_MAX_SIZE (64U * 1024U)

int integration_smoke_supervisor_build_image(const void *payload,
	size_t payload_length, zero_experimental_native_image_t *out_image);
int integration_smoke_supervisor_exit_status(
	const supervisor_exit_record_t *record, int64_t *out_status);
int integration_smoke_supervisor_export_spawn_result(
	const spawn_result_t *result,
	supervisor_runtime_spawn_result_t *out_result);
bool integration_smoke_supervisor_close_complete(int error);
