#include <zero/device_v1/runtime.h>
#include <zero/device_v1/synthetic_manager.h>

bool spawn_regression_object_type_supported(uint16_t type) {
	return type == SPAWN_OBJECT_SYNTHETIC_DEVICE_MANAGER
		|| type == SPAWN_OBJECT_SYNTHETIC_DEVICE_CLAIM
		|| type == SPAWN_OBJECT_SYNTHETIC_DEVICE_RESOURCE
		|| type == SPAWN_OBJECT_DEVICE_IRQ_RESOURCE;
}
#include <zero/experimental/construction_syscall.h>
#include <zero/experimental/endpoint_syscall.h>
#include <zero/experimental/wait_syscall.h>

#define MANAGER_ENDPOINT_DEPTH 4U
#define MANAGER_EXPIRY_DELTA_NS UINT64_C(5000000000)
#define MANAGER_VALUE_BASE UINT64_C(0x53594e5448000000)
#define MANAGER_CLEANUP_ATTEMPTS 4U

typedef struct manager_packet {
	zero_experimental_endpoint_send_descriptor_t send;
	zero_experimental_endpoint_receive_descriptor_t receive;
	zero_synthetic_driver_v1_message_t message;
} manager_packet_t;

static uint64_t manager_now(void) {
	int64_t now = zero_syscall6(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0, 0);
	return now < 0 ? 0 : (uint64_t)now;
}

static void manager_diagnostic(zero_synthetic_manager_v1_workspace_t *w,
		uint32_t stage) {
	w->diagnostic_stage = stage;
	if(w->active_config && w->active_config->diagnostic_words) {
		w->active_config->diagnostic_words[1] = w->failure_stage;
		w->active_config->diagnostic_words[2] = stage;
		w->active_config->diagnostic_words[3] = w->generation;
		w->active_config->diagnostic_words[4] = w->spawn.process_handle;
		w->active_config->diagnostic_words[5] = w->command;
		w->active_config->diagnostic_words[6] = w->reply;
	}
}

static int manager_endpoint_create(const zero_synthetic_manager_v1_config_t *c,
		uint64_t *out_handle) {
	zero_experimental_endpoint_create_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
		.queue_depth = MANAGER_ENDPOINT_DEPTH,
		.maximum_inline_bytes = sizeof(zero_synthetic_driver_v1_message_t),
		.maximum_queued_inline_bytes = MANAGER_ENDPOINT_DEPTH
			* sizeof(zero_synthetic_driver_v1_message_t),
		.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.resource_domain = c->resource_domain,
	};
	descriptor.lifetime_owner_process = c->manager_process;
	int64_t handle = zero_experimental_endpoint_create(&descriptor);
	if(handle < 0) return (int)handle;
	*out_handle = (uint64_t)handle;
	return 0;
}

static int manager_prepare_start(void *opaque, uint64_t process,
		uint64_t process_identity) {
	zero_synthetic_manager_v1_workspace_t *w = opaque;
	const zero_synthetic_manager_v1_config_t *c = w->active_config;
	int error = manager_endpoint_create(c, &w->command);
	w->diagnostic_stage = 311;
	if(error == 0) error = manager_endpoint_create(c, &w->reply);
	if(error == 0) w->diagnostic_stage = 312;
	uint64_t now = manager_now();
	syscall_synthetic_device_propose_descriptor_t propose = {
		.size = sizeof(propose), .version = SYSCALL_ABI_VERSION,
		.owner_process = process, .expiry_ns = now + MANAGER_EXPIRY_DELTA_NS,
		.device_identity = w->snapshot.device_identity,
	};
	if(error == 0) error = (int)zero_synthetic_propose(c->manager, &propose);
	if(error == 0) w->diagnostic_stage = 313;
	if(error == 0 && propose.proposal.owner_identity != process_identity)
		error = -SYSCALL_ESTALE;
	syscall_synthetic_device_accept_descriptor_t accept = {
		.size = sizeof(accept), .version = SYSCALL_ABI_VERSION,
		.owner_process = process, .rights = CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		.capability_flags = CAP_ENTRY_REVOCABLE,
		.proposal_handle = propose.proposal_handle,
	};
	int64_t handle = error == 0 ? zero_synthetic_accept(c->manager, &accept) : error;
	if(handle < 0) error = (int)handle;
	else w->claim = (uint64_t)handle;
	if(error == 0) w->diagnostic_stage = 314;
	if(error != 0 && propose.proposal_handle) {
		int close_error = (int)zero_cap_close(propose.proposal_handle);
		if(close_error != 0 && close_error != -SYSCALL_EBADF
				&& close_error != -SYSCALL_ESTALE
				&& close_error != -SYSCALL_EKEYREVOKED && error == 0)
			error = close_error;
	}
	syscall_synthetic_device_resource_derive_descriptor_t derive = {
		.size = sizeof(derive), .version = SYSCALL_ABI_VERSION,
		.device_identity = w->snapshot.device_identity,
		.resource_identity = w->snapshot.resource_identity,
		.length = w->snapshot.resource_length,
		.resource_rights = w->snapshot.resource_rights,
		.rights = w->snapshot.resource_type == SYSCALL_DEVICE_RESOURCE_PIO
			? CAP_RIGHT_DEVICE_PIO_ALL : CAP_RIGHT_SYNTHETIC_DEVICE_ALL,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
	};
	handle = error == 0 ? zero_synthetic_resource_derive(w->claim, &derive) : error;
	if(handle < 0) error = (int)handle;
	else w->resource = (uint64_t)handle;
	if(error == 0) w->diagnostic_stage = 315;
	syscall_synthetic_device_resource_derive_descriptor_t irq_derive = {
		.size = sizeof(irq_derive), .version = SYSCALL_ABI_VERSION,
		.device_identity = w->irq_snapshot.device_identity,
		.resource_identity = w->irq_snapshot.resource_identity,
		.length = w->irq_snapshot.resource_length,
		.resource_rights = w->irq_snapshot.resource_rights,
		.rights = CAP_RIGHT_DEVICE_IRQ_ALL,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
	};
	handle = error == 0 ? zero_synthetic_resource_derive(w->claim,
		&irq_derive) : error;
	if(handle < 0) error = (int)handle;
	else w->irq_resource = (uint64_t)handle;
	if(error == 0) w->diagnostic_stage = 316;
	if(error != 0) return error;
	w->installs[0].source_handle = w->command;
	w->installs[1].source_handle = w->reply;
	w->installs[2].source_handle = w->resource;
	w->installs[3].source_handle = w->irq_resource;
	return 0;
}

static bool manager_close_terminal(int error) {
	return error == 0 || error == -SYSCALL_EBADF
		|| error == -SYSCALL_ESTALE || error == -SYSCALL_EKEYREVOKED;
}

static int manager_close_handle(uint64_t *handle) {
	if(*handle == 0) return 0;
	int error = (int)zero_cap_close(*handle);
	if(manager_close_terminal(error)) {
		*handle = 0;
		return 0;
	}
	return error;
}

static int manager_prepare_start_abort(void *opaque) {
	zero_synthetic_manager_v1_workspace_t *w = opaque;
	int first_error = 0;
	if(w->claim) {
		int error = (int)zero_synthetic_revoke(w->claim);
		if(error != 0 && error != -SYSCALL_EBADF
				&& error != -SYSCALL_ESTALE
				&& error != -SYSCALL_EKEYREVOKED && first_error == 0)
			first_error = error;
	}
	uint64_t *handles[] = { &w->irq_resource, &w->resource, &w->claim,
		&w->reply, &w->command };
	for(size_t i = 0; i < sizeof(handles) / sizeof(handles[0]); i++) {
		int error = manager_close_handle(handles[i]);
		if(error != 0 && first_error == 0) first_error = error;
	}
	return first_error;
}

static int manager_prepare_start_commit(void *opaque) {
	(void)opaque;
	return 0;
}

static int manager_build_image(const zero_synthetic_manager_v1_config_t *c,
		zero_synthetic_manager_v1_workspace_t *w) {
	size_t data_offset = ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE
		+ ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE;
	if(!c->driver_image || c->driver_image_size == 0
			|| data_offset + c->driver_image_size > sizeof(w->wire))
		return -SYSCALL_E2BIG;
	memset(w->wire, 0, sizeof(w->wire));
	((uint32_t *)w->wire)[0] =
		ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC;
	((uint16_t *)w->wire)[2] =
		ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION;
	((uint64_t *)w->wire)[1] = data_offset + c->driver_image_size;
	((uint64_t *)w->wire)[2] = c->child_code_address;
	((uint32_t *)w->wire)[6] = 1;
	((uint32_t *)w->wire)[7] =
		ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE;
	uint8_t *record = w->wire
		+ ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE;
	((uint64_t *)record)[0] = c->child_code_address;
	((uint64_t *)record)[1] = (c->driver_image_size + ZERO_PAGE_SIZE - 1)
		& ~(ZERO_PAGE_SIZE - 1);
	((uint64_t *)record)[2] = data_offset;
	((uint64_t *)record)[3] = c->driver_image_size;
	((uint32_t *)record)[8] = ZERO_EXPERIMENTAL_NATIVE_IMAGE_PROT_RX;
	memcpy(w->wire + data_offset, c->driver_image, c->driver_image_size);
	w->wire_size = data_offset + c->driver_image_size;
	zero_experimental_native_image_policy_t policy = {
		.virtual_address_min = ZERO_USER_VADDR_MIN,
		.virtual_address_max = ZERO_USER_VADDR_MAX, .page_size = ZERO_PAGE_SIZE,
	};
	return zero_experimental_native_image_parse_wire_v1(w->wire,
		w->wire_size, &policy, &w->image)
		== ZERO_EXPERIMENTAL_NATIVE_IMAGE_OK ? 0 : -SYSCALL_EINVAL;
}

static int manager_receive(uint64_t endpoint, manager_packet_t *packet) {
	memset(packet, 0, sizeof(*packet));
	packet->receive.size = sizeof(packet->receive) + sizeof(packet->message);
	packet->receive.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	packet->receive.flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT;
	packet->receive.deadline_ns = UINT64_MAX;
	packet->receive.inline_capacity = sizeof(packet->message);
	packet->receive.inline_offset = offsetof(manager_packet_t, message)
		- offsetof(manager_packet_t, receive);
	int error = (int)zero_experimental_endpoint_receive(endpoint,
		&packet->receive);
	return error == 0 && packet->receive.inline_length == sizeof(packet->message)
		? 0 : error != 0 ? error : -SYSCALL_EMSGSIZE;
}

static int manager_command(zero_synthetic_manager_v1_workspace_t *w,
		uint16_t opcode, uint64_t request, uint64_t value, uint64_t sequence,
		zero_synthetic_driver_v1_message_t *out) {
	manager_packet_t packet = {0};
	packet.send.size = offsetof(manager_packet_t, message)
		+ sizeof(packet.message);
	packet.send.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	packet.send.inline_length = sizeof(packet.message);
	packet.send.inline_offset = offsetof(manager_packet_t, message);
	packet.message.magic = ZERO_SYNTHETIC_DRIVER_V1_MESSAGE_MAGIC;
	packet.message.version = ZERO_SYNTHETIC_DRIVER_V1_VERSION;
	packet.message.opcode = opcode;
	packet.message.size = sizeof(packet.message);
	packet.message.generation = w->generation;
	packet.message.request_id = request;
	if(opcode == ZERO_SYNTHETIC_DRIVER_V1_WRITE_REGISTER
			|| opcode == ZERO_SYNTHETIC_DRIVER_V1_READ_REGISTER) {
		packet.message.payload.register_access.value = value;
		packet.message.payload.register_access.width = sizeof(uint64_t);
	} else packet.message.payload.notification.sequence = sequence;
	manager_diagnostic(w, UINT32_C(0x42000000) | opcode);
	int error = (int)zero_experimental_endpoint_send(w->command, &packet.send);
	if(error == 0)
		manager_diagnostic(w, UINT32_C(0x43000000) | opcode);
	if(error == 0) error = manager_receive(w->reply, &packet);
	if(error == 0) *out = packet.message;
	return error;
}

static int manager_spawn_generation(const zero_synthetic_manager_v1_config_t *c,
		zero_synthetic_manager_v1_workspace_t *w, uint64_t generation) {
	memset(&w->spawn, 0, sizeof(w->spawn));
	w->command = w->reply = w->claim = w->resource = w->irq_resource = 0;
	w->generation = generation;
	zero_synthetic_driver_v1_bootstrap_t bootstrap = {
		.magic = ZERO_SYNTHETIC_DRIVER_V1_BOOTSTRAP_MAGIC,
		.version = ZERO_SYNTHETIC_DRIVER_V1_VERSION,
		.size = sizeof(bootstrap), .generation = generation,
		.resource_type = w->snapshot.resource_type,
		.resource_length = (uint32_t)w->snapshot.resource_length,
		.resource_base = w->snapshot.resource_base,
	};
	w->installs[0] = (spawn_cap_install_t) {
		.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
		.bootstrap_tag = offsetof(zero_synthetic_driver_v1_bootstrap_t,
			command_receive), .operation = SPAWN_CAP_DERIVE,
		.expected_object_type = SPAWN_OBJECT_ENDPOINT,
	};
	w->installs[1] = (spawn_cap_install_t) {
		.rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | CAP_RIGHT_CLOSE,
		.bootstrap_tag = offsetof(zero_synthetic_driver_v1_bootstrap_t, reply_send),
		.operation = SPAWN_CAP_DERIVE,
		.expected_object_type = SPAWN_OBJECT_ENDPOINT,
	};
	w->installs[2] = (spawn_cap_install_t) {
		.rights = (w->snapshot.resource_type == SYSCALL_DEVICE_RESOURCE_PIO
			? CAP_RIGHT_DEVICE_PIO_ALL : CAP_RIGHT_SYNTHETIC_DEVICE_ALL)
			| CAP_RIGHT_CLOSE,
		.bootstrap_tag = offsetof(zero_synthetic_driver_v1_bootstrap_t,
			synthetic_resource), .operation = SPAWN_CAP_DERIVE,
		.expected_object_type = SPAWN_OBJECT_SYNTHETIC_DEVICE_RESOURCE,
	};
	w->installs[3] = (spawn_cap_install_t) {
		.rights = CAP_RIGHT_DEVICE_IRQ_ALL,
		.bootstrap_tag = offsetof(zero_synthetic_driver_v1_bootstrap_t,
			irq_resource), .operation = SPAWN_CAP_DERIVE,
		.expected_object_type = SPAWN_OBJECT_DEVICE_IRQ_RESOURCE,
	};
	w->active_config = c;
	zero_spawn_context_t spawn_context = {
		.resource_domain = c->resource_domain,
		.process_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
		.process_capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.thread_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
			| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
			| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE
			| CAP_RIGHT_REVOKE,
		.thread_capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.abi_identity =
			ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
		.loader_staging_address = c->loader_staging_address,
	};
	spawn_request_t request = {
		.image_bytes = w->wire, .image_size = w->wire_size, .image = &w->image,
		.audit_cookie = c->audit_cookie_base + generation,
		.stack_address = c->child_stack_address, .stack_size = ZERO_PAGE_SIZE,
		.stack_pointer = c->child_stack_address + ZERO_PAGE_SIZE - 16,
		.bootstrap_address = c->child_bootstrap_address,
		.bootstrap_bytes = &bootstrap, .bootstrap_size = sizeof(bootstrap),
		.cap_installs = w->installs, .cap_install_count = 4,
		.prepare_start = manager_prepare_start,
		.prepare_start_abort = manager_prepare_start_abort,
		.prepare_start_commit = manager_prepare_start_commit,
		.prepare_start_context = w,
	};
	spawn_transaction_init(&w->transaction);
	spawn_status_t status = spawn_transaction_run(&w->transaction, &request,
		&zero_spawn_syscall_ops, &spawn_context, &w->spawn);
	if(status == SPAWN_OK) return 0;
	int cleanup_error = 0;
	if(w->spawn.started) {
		cleanup_error = (int)zero_experimental_construction_process_terminate(
			w->spawn.process_handle, 0);
		if(cleanup_error == -SYSCALL_EALREADY) cleanup_error = 0;
		if(cleanup_error == 0) {
			zero_experimental_wait_process_wait_descriptor_t wait = {
				.size = sizeof(wait),
				.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
				.deadline_ns = UINT64_MAX,
			};
			cleanup_error = (int)zero_experimental_wait_process_wait(
				w->spawn.process_handle, &wait);
			if(cleanup_error == 0 && wait.exit_record.process_identity
					!= w->spawn.process_identity) cleanup_error = -SYSCALL_ESTALE;
		}
	}
	bool cleanup_complete = false;
	for(uint32_t attempt = 0; attempt < MANAGER_CLEANUP_ATTEMPTS; attempt++) {
		spawn_status_t cleanup = spawn_transaction_cleanup_local(
			&w->transaction, &zero_spawn_syscall_ops, &spawn_context);
		if(cleanup == SPAWN_OK) {
			cleanup_complete = true;
			break;
		}
	}
	if(!cleanup_complete && cleanup_error == 0) cleanup_error = -SYSCALL_EIO;
	if(w->claim) {
		int revoke_error = (int)zero_synthetic_revoke(w->claim);
		if(revoke_error != 0 && revoke_error != -SYSCALL_EBADF
				&& revoke_error != -SYSCALL_ESTALE
				&& revoke_error != -SYSCALL_EKEYREVOKED
				&& cleanup_error == 0) cleanup_error = revoke_error;
	}
	if(w->spawn.rollback_error != 0) return w->spawn.rollback_error;
	if(cleanup_error != 0) return cleanup_error;
	return w->spawn.operation_error != 0 ? w->spawn.operation_error
		: -SYSCALL_EIO;
}

static int manager_verify_generation(zero_synthetic_manager_v1_workspace_t *w,
		uint64_t value) {
	manager_packet_t packet;
	manager_diagnostic(w, 411);
	int error = manager_receive(w->reply, &packet);
	if(error != 0) {
		w->diagnostic_stage = UINT32_C(0x71000000) | ((uint32_t)-error & 0xffff);
		return error;
	}
	if(packet.message.opcode != ZERO_SYNTHETIC_DRIVER_V1_READY
			|| packet.message.generation != w->generation) {
		w->diagnostic_stage = 412;
		return -SYSCALL_EIO;
	}
	if(packet.message.payload.result.status != 0) {
		uint32_t uart_stage = (uint32_t)(packet.message.payload.result.value >> 48);
		uint32_t uart_iir = (uint32_t)(packet.message.payload.result.value >> 40);
		uint32_t uart_lsr = (uint32_t)(packet.message.payload.result.value >> 32);
		w->diagnostic_stage = UINT32_C(0x73000000)
			| ((uart_stage & UINT32_C(0xff)) << 16)
			| ((uart_iir & UINT32_C(0xff)) << 8)
			| (uart_lsr & UINT32_C(0xff));
		return (int)packet.message.payload.result.status;
	}
	if(w->snapshot.resource_type == SYSCALL_DEVICE_RESOURCE_PIO) {
		uint8_t expected = 1;
		if((packet.message.payload.result.value & 0x0f) != expected) {
			w->diagnostic_stage = UINT32_C(0x74000000)
				| ((uint32_t)(packet.message.payload.result.sequence >> 56) << 16)
				| ((uint32_t)expected << 8)
				| ((uint32_t)packet.message.payload.result.value & UINT32_C(0xff));
			return -SYSCALL_EIO;
		}
		return 0;
	}
	zero_synthetic_driver_v1_message_t result;
	error = manager_command(w, ZERO_SYNTHETIC_DRIVER_V1_WRITE_REGISTER, 1,
		value, 0, &result);
	if(error != 0 || result.payload.result.status != 0
			|| result.payload.result.value != value
			|| result.payload.result.sequence != 0) return -SYSCALL_EIO;
	error = manager_command(w, ZERO_SYNTHETIC_DRIVER_V1_READ_REGISTER, 2,
		0, 0, &result);
	if(error != 0 || result.payload.result.status != 0
			|| result.payload.result.value != value
			|| result.payload.result.sequence != 1) return -SYSCALL_EIO;
	error = manager_command(w, ZERO_SYNTHETIC_DRIVER_V1_WAIT_NOTIFICATION, 3,
		0, 0, &result);
	if(error != 0 || result.payload.result.status != 0
			|| result.payload.result.sequence != 1) return -SYSCALL_EIO;
	error = manager_command(w, ZERO_SYNTHETIC_DRIVER_V1_ACK_NOTIFICATION, 4,
		0, 1, &result);
	return error == 0 && result.opcode == ZERO_SYNTHETIC_DRIVER_V1_ACK
		&& result.payload.result.status == 0
		&& result.payload.result.sequence == 1 ? 0 : -SYSCALL_EIO;
}

static int manager_stop_generation(zero_synthetic_manager_v1_workspace_t *w) {
	manager_diagnostic(w, 51);
	zero_synthetic_driver_v1_message_t result;
	int error = manager_command(w, ZERO_SYNTHETIC_DRIVER_V1_EXIT, 5, 0, 0,
		&result);
	if(error != 0 || result.opcode != ZERO_SYNTHETIC_DRIVER_V1_RESULT
			|| result.generation != w->generation
			|| result.payload.result.status != 0
			|| result.payload.result.value != 0) return -SYSCALL_EIO;
	zero_experimental_wait_process_wait_descriptor_t wait = {
		.size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		.deadline_ns = UINT64_MAX,
	};
	manager_diagnostic(w, 52);
	error = (int)zero_experimental_wait_process_wait(w->spawn.process_handle,
		&wait);
	if(error != 0 || wait.exit_record.process_identity != w->spawn.process_identity)
		return error != 0 ? error : -SYSCALL_ESTALE;
	int64_t old_access;
	w->diagnostic_stage = 53;
	if(w->snapshot.resource_type == SYSCALL_DEVICE_RESOURCE_PIO)
		old_access = zero_device_pio_read(w->resource, 5, 1);
	else {
		syscall_synthetic_device_register_descriptor_t read = {
			.size = sizeof(read), .version = SYSCALL_ABI_VERSION,
		};
		old_access = zero_synthetic_read(w->resource, &read);
	}
	if(old_access == -SYSCALL_EKEYREVOKED) return 0;
	if(old_access == -SYSCALL_EPIPE) old_access = -SYSCALL_EKEYREVOKED;
	int64_t old_irq_access = zero_device_irq_mask(w->irq_resource);
	if(old_irq_access == -SYSCALL_EPIPE)
		old_irq_access = -SYSCALL_EKEYREVOKED;
	if(old_irq_access != -SYSCALL_EKEYREVOKED && old_irq_access != 0)
		return (int)old_irq_access;
	w->diagnostic_stage = 54;
	int64_t claim_status = zero_synthetic_revoke(w->claim);
	if(claim_status == -SYSCALL_EKEYREVOKED) return 0;
	if(claim_status != 0) return (int)claim_status;
	w->diagnostic_stage = 55;
	if(w->snapshot.resource_type == SYSCALL_DEVICE_RESOURCE_PIO)
		old_access = zero_device_pio_read(w->resource, 5, 1);
	else {
		syscall_synthetic_device_register_descriptor_t read = {
			.size = sizeof(read), .version = SYSCALL_ABI_VERSION,
		};
		old_access = zero_synthetic_read(w->resource, &read);
	}
	if(old_access == -SYSCALL_EPIPE) old_access = -SYSCALL_EKEYREVOKED;
	if(old_access != -SYSCALL_EKEYREVOKED)
		return -SYSCALL_EFAULT;
	old_irq_access = zero_device_irq_mask(w->irq_resource);
	if(old_irq_access == -SYSCALL_EPIPE)
		old_irq_access = -SYSCALL_EKEYREVOKED;
	if(old_irq_access != -SYSCALL_EKEYREVOKED) return -SYSCALL_EFAULT;
	return 0;
}

static int manager_close_generation(zero_synthetic_manager_v1_workspace_t *w) {
	int first_error = 0;
	for(uint32_t i = 0; i < w->spawn.cleanup_handle_count; i++)
		if(w->spawn.cleanup_handles[i]) {
			int error = (int)zero_cap_close(w->spawn.cleanup_handles[i]);
			if(manager_close_terminal(error)) w->spawn.cleanup_handles[i] = 0;
			else if(first_error == 0) first_error = error;
		}
	uint64_t *handles[] = { &w->irq_resource, &w->resource, &w->claim,
		&w->command, &w->reply,
		&w->spawn.process_handle };
	for(size_t i = 0; i < sizeof(handles) / sizeof(handles[0]); i++) {
		int error = manager_close_handle(handles[i]);
		if(error != 0 && first_error == 0) first_error = error;
	}
	return first_error;
}

int zero_synthetic_manager_v1_verify_lifecycle(
		const zero_synthetic_manager_v1_config_t *config,
		zero_synthetic_manager_v1_workspace_t *workspace) {
	if(!config || !workspace || !config->manager || !config->resource_domain
			|| !config->manager_process)
		return -SYSCALL_EINVAL;
	memset(workspace, 0, sizeof(*workspace));
	workspace->failure_stage = 1;
	int error = manager_build_image(config, workspace);
	uint64_t previous_generation = 0;
	for(uint64_t incarnation = 1; error == 0 && incarnation <= 2; incarnation++) {
		workspace->diagnostic_stage = (uint32_t)(100 + incarnation);
		workspace->snapshot = (syscall_synthetic_device_snapshot_descriptor_t) {
			.size = sizeof(workspace->snapshot), .version = SYSCALL_ABI_VERSION,
			.device_index = config->device_index,
		};
		workspace->irq_snapshot = (syscall_synthetic_device_snapshot_descriptor_t) {
			.size = sizeof(workspace->irq_snapshot),
			.version = SYSCALL_ABI_VERSION,
			.device_index = config->device_index,
			.resource_index = 1,
		};
		workspace->failure_stage = 2;
		workspace->diagnostic_stage = (uint32_t)(200 + incarnation);
		error = (int)zero_synthetic_snapshot(config->manager, &workspace->snapshot);
		if(error == 0) error = (int)zero_synthetic_snapshot(config->manager,
			&workspace->irq_snapshot);
		uint64_t generation = workspace->snapshot.device_generation;
		if(error == 0 && (workspace->snapshot.resource_count != 2
				|| workspace->irq_snapshot.resource_count != 2
				|| workspace->irq_snapshot.resource_type
					!= SYSCALL_DEVICE_RESOURCE_IRQ
				|| workspace->irq_snapshot.resource_base != 0
				|| workspace->irq_snapshot.device_generation != generation))
			error = -SYSCALL_ESTALE;
		if(error == 0 && (generation == 0 || (previous_generation != 0
				&& generation <= previous_generation)))
			error = -SYSCALL_ESTALE;
		workspace->failure_stage = 3;
		workspace->diagnostic_stage = (uint32_t)(300 + incarnation);
		if(error == 0) error = manager_spawn_generation(config, workspace,
			generation);
		workspace->failure_stage = 4;
		if(error == 0) {
			workspace->diagnostic_stage = (uint32_t)(400 + incarnation);
			error = manager_verify_generation(workspace,
				MANAGER_VALUE_BASE | generation);
		}
		workspace->failure_stage = 5;
		if(error == 0) {
			workspace->diagnostic_stage = (uint32_t)(500 + incarnation);
			error = manager_stop_generation(workspace);
		}
		if(error == 0) previous_generation = generation;
		int close_error = 0;
		for(uint32_t attempt = 0; attempt < MANAGER_CLEANUP_ATTEMPTS; attempt++) {
			close_error = manager_close_generation(workspace);
			if(close_error == 0) break;
		}
		if(error == 0) {
			workspace->failure_stage = 6;
			workspace->diagnostic_stage = (uint32_t)(600 + incarnation);
			error = close_error;
		}
	}
	if(error == 0) workspace->failure_stage = 0;
	return error;
}
