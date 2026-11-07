#pragma once

#include <stdint.h>

#include <kernel/device_discovery.h>
#include <kernel/process.h>

/*
 * Translate the public fixed publish request into the internal publication
 * record. No authority is derived here; the caller must still hold the
 * catalog capability and the publish right.
 */
int device_publish_request_decode(
	const zero_experimental_device_publish_request_t *request,
	device_discovery_publication_t *publication);

int64_t device_publish_syscall(process_t *process, cap_handle_t catalog_handle,
	uintptr_t user_request);
