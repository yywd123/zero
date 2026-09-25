#include <kernel/endpoint_capability.h>
#include <kernel/resource_domain.h>

#include <kernel/syscall_descriptor.h>
#include <kernel/user_output_transaction.h>
#include <kernel/user_copy.h>
#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/wait_token_capability.h>
#include <kernel/wait_operation.h>

#include <mm/kmalloc.h>
#include <mm/memory_slice.h>

#include <kernel/panic.h>
#include <utils/memutils.h>

typedef struct endpoint_wait_attachment endpoint_wait_attachment_t;

typedef struct endpoint_wait_operation {
	wait_operation_t operation;
	endpoint_waiter_t source;
	deadline_node_t deadline;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t token_participant;
	endpoint_wait_attachment_t *attachments[ENDPOINT_MAX_ATTACHMENTS];
	endpoint_t *endpoint;
	wait_token_object_t *token;
	uint8_t *snapshot;
	uint64_t deadline_generation;
	uint32_t dependency_count;
	bool deadline_charged;
} endpoint_wait_operation_t;

typedef struct endpoint_receive_output {
	user_output_transaction_t transaction;
	const uint8_t *snapshot;
	uint32_t attachments_offset;
	uint32_t attachment_bytes;
	uint32_t inline_offset;
	uint32_t inline_length;
} endpoint_receive_output_t;

static void endpoint_receive_output_publish(void *context) {
	endpoint_receive_output_t *output = context;
	user_output_transaction_publish_span(&output->transaction, 0,
		output->snapshot, ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE);
	if(output->attachment_bytes)
		user_output_transaction_publish_span(&output->transaction,
			output->attachments_offset,
			output->snapshot + output->attachments_offset,
			output->attachment_bytes);
	if(output->inline_length)
		user_output_transaction_publish_span(&output->transaction,
			output->inline_offset, output->snapshot + output->inline_offset,
			output->inline_length);
	user_output_transaction_finalize(&output->transaction);
}

struct endpoint_wait_attachment {
	capability_dependency_t dependency;
	wait_operation_participant_t participant;
	capability_authority_ref_t authority;
	endpoint_wait_operation_t *wait;
};

static void endpoint_syscall_finish_token(wait_token_object_t *token, int ret);

static endpoint_wait_operation_t *endpoint_wait_from_participant(
		wait_operation_participant_t *participant, size_t offset) {
	return (endpoint_wait_operation_t *)((uintptr_t)participant - offset);
}

static void endpoint_wait_source_detach(
		wait_operation_participant_t *participant) {
	endpoint_wait_operation_t *wait = endpoint_wait_from_participant(participant,
		offsetof(endpoint_wait_operation_t, source_participant));
	if(endpoint_waiter_try_detach_operation(&wait->source))
		(void)wait_operation_participant_settle(participant);
}

static void endpoint_wait_deadline_detach(
		wait_operation_participant_t *participant) {
	endpoint_wait_operation_t *wait = endpoint_wait_from_participant(participant,
		offsetof(endpoint_wait_operation_t, deadline_participant));
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void endpoint_wait_token_detach(
		wait_operation_participant_t *participant) {
	endpoint_wait_operation_t *wait = endpoint_wait_from_participant(participant,
		offsetof(endpoint_wait_operation_t, token_participant));
	if(wait_token_unlink_operation(&wait->token->token, &wait->operation))
		(void)wait_operation_participant_settle(participant);
}

static void endpoint_wait_dependency_detach(
		wait_operation_participant_t *participant) {
	endpoint_wait_attachment_t *attachment = container_of(participant,
		endpoint_wait_attachment_t, participant);
	if(capability_dependency_try_detach(&attachment->dependency))
		(void)wait_operation_participant_settle(participant);
}

static void endpoint_wait_operation_release(wait_operation_t *operation) {
	endpoint_wait_operation_t *wait = container_of(operation,
		endpoint_wait_operation_t, operation);
	if(wait->deadline_charged) {
		if(resource_account_debit(operation->account, RESOURCE_DEADLINES, 1) != 0)
			panic("endpoint wait: deadline charge mismatch");
	}
	for(uint32_t i = 0; i < wait->dependency_count; i++) {
		endpoint_wait_attachment_t *attachment = wait->attachments[i];
		if(!attachment) continue;
		capability_authority_ref_release(&attachment->authority);
		kfree(attachment);
	}
	if(wait->token) wait_token_object_put(wait->token);
	if(wait->endpoint) endpoint_put(wait->endpoint);
	kfree(wait->snapshot);
}

static bool endpoint_wait_restore_retry_owners(endpoint_wait_operation_t *wait,
		endpoint_t **endpoint, wait_token_object_t **token, uint8_t **snapshot,
		capability_authority_ref_t *authorities) {
	endpoint_t *cleanup_endpoint = NULL;
	wait_token_object_t *cleanup_token = NULL;
	capability_authority_ref_t cleanup_authorities[ENDPOINT_MAX_ATTACHMENTS] = {0};
	if(!endpoint_try_get(wait->endpoint)) return false;
	cleanup_endpoint = wait->endpoint;
	if(wait->token) {
		if(!kobject_try_get(&wait->token->object)) {
			endpoint_put(cleanup_endpoint);
			return false;
		}
		cleanup_token = wait->token;
	}
	for(uint32_t i = 0; i < wait->dependency_count; i++) {
		endpoint_wait_attachment_t *attachment = wait->attachments[i];
		if(!kobject_try_get(attachment->authority.object)) {
			for(uint32_t prior = 0; prior < i; prior++)
				capability_authority_ref_release(&cleanup_authorities[prior]);
			if(cleanup_token) wait_token_object_put(cleanup_token);
			endpoint_put(cleanup_endpoint);
			return false;
		}
		cleanup_authorities[i] = attachment->authority;
	}
	*endpoint = wait->endpoint;
	wait->endpoint = cleanup_endpoint;
	*token = wait->token;
	wait->token = cleanup_token;
	*snapshot = wait->snapshot;
	wait->snapshot = NULL;
	for(uint32_t i = 0; i < wait->dependency_count; i++) {
		authorities[i] = wait->attachments[i]->authority;
		wait->attachments[i]->authority = cleanup_authorities[i];
	}
	return true;
}

static void endpoint_syscall_dependency_wake(void *context, int error) {
	endpoint_wait_attachment_t *attachment = context;
	endpoint_wait_operation_t *wait = attachment->wait;
	if(wait_operation_complete(&wait->operation, WAIT_RESULT_REVOKED, error))
		(void)sched_wait_operation_wake(&wait->operation);
	(void)wait_operation_participant_settle(&attachment->participant);
}

static void endpoint_syscall_deadline_expire(void *context,
		uint64_t generation) {
	endpoint_wait_operation_t *wait = context;
	if(wait->deadline_generation != generation) return;
	if(wait_operation_complete(&wait->operation, WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
}

static int endpoint_syscall_wait_once(endpoint_t **endpoint_owner,
		endpoint_wait_kind_t kind, uint32_t inline_length,
		uint32_t attachment_count, uint64_t slice_bytes,
		uint64_t deadline_ns, wait_token_object_t **token_owner,
		resource_account_t *account, uint8_t **snapshot_owner,
		capability_table_t *source_table, const capability_batch_item_t *items,
		capability_authority_ref_t *authorities, uint32_t dependency_count) {
	endpoint_t *endpoint = *endpoint_owner;
	wait_token_object_t *token = *token_owner;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(account, sizeof(endpoint_wait_operation_t),
		endpoint_wait_operation_release, &base);
	if(ret != 0) return ret;
	endpoint_wait_operation_t *wait = container_of(base,
		endpoint_wait_operation_t, operation);
	endpoint_waiter_init(&wait->source);
	deadline_node_init(&wait->deadline);
	wait->dependency_count = dependency_count;
	wait->endpoint = endpoint;
	wait->token = token;
	wait->snapshot = *snapshot_owner;
	*endpoint_owner = NULL;
	*token_owner = NULL;
	*snapshot_owner = NULL;
	for(uint32_t i = 0; i < dependency_count; i++) {
		endpoint_wait_attachment_t *attachment = kmalloc(sizeof(*attachment), 0);
		if(!attachment) {
			ret = -ENOMEM;
			goto fail;
		}
		memset(attachment, 0, sizeof(*attachment));
		capability_dependency_init(&attachment->dependency);
		attachment->authority = authorities[i];
		attachment->wait = wait;
		wait->attachments[i] = attachment;
		authorities[i] = (capability_authority_ref_t){0};
	}
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(account, RESOURCE_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
	}
	ret = sched_wait_operation_install_current(&wait->operation);
	if(ret != 0) goto fail;
	for(uint32_t i = 0; i < dependency_count; i++) {
		endpoint_wait_attachment_t *attachment = wait->attachments[i];
		ret = wait_operation_participant_attach(&wait->operation,
			&attachment->participant, endpoint_wait_dependency_detach);
		if(ret != 0) goto abandon;
		ret = capability_dependency_attach(source_table, items[i].source,
			&attachment->authority, endpoint_syscall_dependency_wake,
			attachment, &attachment->dependency);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&attachment->participant);
			goto abandon;
		}
	}
	endpoint_send_shape_t shape = {
		.inline_length = inline_length,
		.attachment_count = attachment_count,
		.slice_bytes = slice_bytes,
	};
	ret = endpoint_waiter_attach_operation(endpoint, &wait->source, kind,
		kind == ENDPOINT_WAIT_SEND ? &shape : NULL, &wait->operation,
		&wait->source_participant, endpoint_wait_source_detach, false);
	if(ret != 0) goto abandon;
	if(deadline_ns != UINT64_MAX) {
		wait->deadline_generation = 1;
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->deadline_participant, endpoint_wait_deadline_detach);
		if(ret != 0) goto abandon;
		ret = deadline_attach(&wait->deadline, deadline_ns,
			wait->deadline_generation, endpoint_syscall_deadline_expire, wait);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->deadline_participant);
			goto abandon;
		}
	}
	if(token) {
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->token_participant, endpoint_wait_token_detach);
		if(ret != 0) goto abandon;
		ret = wait_token_link_operation(&token->token, &wait->operation);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->token_participant);
			goto abandon;
		}
	}
	if(sched_wait_operation_block_current(&wait->operation)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(&wait->operation,
		&detail);
	switch(result) {
		case WAIT_RESULT_CONDITION:
			ret = endpoint_wait_restore_retry_owners(wait, endpoint_owner,
				token_owner, snapshot_owner, authorities) ? 0 : -EOBJCLOSED;
			break;
		case WAIT_RESULT_TIMEOUT: ret = -ETIMEDOUT; break;
		case WAIT_RESULT_CANCELED: ret = -ECANCELED; break;
		case WAIT_RESULT_CLOSED: ret = -EOBJCLOSED; break;
		case WAIT_RESULT_REVOKED:
			ret = detail ? detail : -EKEYREVOKED;
			break;
		case WAIT_RESULT_THREAD_DEATH:
		default: ret = -ECANCELED; break;
	}
	if(ret != 0) endpoint_syscall_finish_token(wait->token, ret);
	sched_wait_operation_frame_complete(&wait->operation);
	return ret;

abandon:
	if(ret == 1) {
		if(!endpoint_wait_restore_retry_owners(wait, endpoint_owner, token_owner,
				snapshot_owner, authorities))
			ret = -EOBJCLOSED;
	} else {
		endpoint_syscall_finish_token(wait->token, ret);
	}
	(void)sched_wait_operation_abandon(&wait->operation);
	wait_operation_put(&wait->operation);
	return ret == 1 ? 0 : ret;
fail:
	if(wait->endpoint) {
		*endpoint_owner = wait->endpoint;
		wait->endpoint = NULL;
		*token_owner = wait->token;
		wait->token = NULL;
		*snapshot_owner = wait->snapshot;
		wait->snapshot = NULL;
		for(uint32_t i = 0; i < dependency_count; i++) {
			endpoint_wait_attachment_t *attachment = wait->attachments[i];
			if(!attachment) continue;
			authorities[i] = attachment->authority;
			attachment->authority = (capability_authority_ref_t){0};
		}
	}
	wait_operation_put(&wait->operation);
	return ret == 1 ? 0 : ret;
}

static void endpoint_syscall_finish_token(wait_token_object_t *token, int ret) {
	if(!token) return;
	wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
		: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
		: ret == -ECANCELED ? WAIT_RESULT_CANCELED
		: (ret == -EOBJCLOSED || ret == -EPEERDEAD) ? WAIT_RESULT_CLOSED
		: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
			? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
	(void)wait_token_object_finish(token, result);
}

static int endpoint_syscall_escrow_slice_bytes(const cap_escrow_t *escrow,
		uint64_t *out_bytes) {
	uint64_t bytes = 0;
	for(uint32_t i = 0; i < cap_escrow_count(escrow); i++) {
		uint64_t length;
		int ret = cap_escrow_memory_slice_length(escrow, i, &length);
		if(ret != 0) return ret;
		if(length > UINT64_MAX - bytes) return -EOVERFLOW;
		bytes += length;
	}
	*out_bytes = bytes;
	return 0;
}

static int endpoint_syscall_freeze_authorities(
		const cap_escrow_t *escrow,
		capability_authority_ref_t frozen[ENDPOINT_MAX_ATTACHMENTS]) {
	for(uint32_t i = 0; i < cap_escrow_count(escrow); i++) {
		if(cap_escrow_item_authority_acquire(escrow, i, &frozen[i]) != 0) {
			for(uint32_t prior = 0; prior < i; prior++)
				capability_authority_ref_release(&frozen[prior]);
			return -EOBJCLOSED;
		}
	}
	return 0;
}

static void endpoint_syscall_release_authorities(
		capability_authority_ref_t frozen[ENDPOINT_MAX_ATTACHMENTS],
		uint32_t count) {
	for(uint32_t i = 0; i < count; i++)
		capability_authority_ref_release(&frozen[i]);
}

static int endpoint_capability_lookup(process_t *process, cap_handle_t handle,
		uint64_t rights, bool inspect, endpoint_t **out_endpoint) {
	if(!process || !out_endpoint) return -EINVAL;
	*out_endpoint = NULL;
	kobject_t *base = NULL;
	int ret = inspect
		? capability_lookup_inspect(&process->capabilities, handle,
			KOBJECT_TYPE_ENDPOINT, rights, &base)
		: capability_lookup(&process->capabilities, handle,
			KOBJECT_TYPE_ENDPOINT, rights, &base);
	if(ret == 0) *out_endpoint = endpoint_from_kobject(base);
	return ret;
}

int64_t endpoint_capability_create_syscall(process_t *process,
		uintptr_t user_descriptor) {
	zero_experimental_endpoint_create_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_ENDPOINT_CREATE_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0
			|| descriptor.reserved1 != 0
			|| descriptor.reserved2 != 0 || descriptor.rights == 0
			|| (descriptor.rights & ~ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK)
			|| (descriptor.capability_flags & ~CAP_ENTRY_FLAGS_MASK))
		return -EINVAL;

	endpoint_limits_t limits = {
		.queue_depth = descriptor.queue_depth,
		.maximum_inline_bytes = descriptor.maximum_inline_bytes,
		.maximum_attachments = descriptor.maximum_attachments,
		.maximum_queued_inline_bytes = descriptor.maximum_queued_inline_bytes,
		.maximum_queued_slice_bytes = descriptor.maximum_queued_slice_bytes,
		.maximum_slice_bytes_per_message
			= descriptor.maximum_slice_bytes_per_message,
	};
	resource_domain_t *domain = NULL;
	if(descriptor.resource_domain == 0) return -EINVAL;
	ret = resource_domain_lookup(process, descriptor.resource_domain,
		ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_ENDPOINT,
		&domain);
	if(ret != 0) return ret;
	resource_account_t *account = &domain->account;
	process_t *owner = NULL;
	if(descriptor.lifetime_owner_process != 0) {
		ret = process_capability_lookup(process,
			descriptor.lifetime_owner_process,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME, &owner);
		if(ret != 0) {
			kobject_put(&domain->object);
			return ret;
		}
	}
	endpoint_t *endpoint = NULL;
	ret = endpoint_create(account,
		PROCESS_RESOURCE_ENDPOINT_FIXED, PROCESS_RESOURCE_QUEUED_MESSAGE,
		&limits, &endpoint);
	if(ret == 0 && owner) ret = endpoint_bind_owner(endpoint, owner);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = capability_install(&process->capabilities,
		endpoint_kobject(endpoint), descriptor.rights,
		descriptor.capability_flags, &handle);
	if(ret != 0 && endpoint) endpoint_unbind_owner(endpoint);
	if(endpoint) endpoint_put(endpoint);
	if(owner) kobject_put(&owner->object);
	if(domain) kobject_put(&domain->object);
	return ret == 0 ? (int64_t)handle : ret;
}

#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>

int endpoint_test_fault_transaction(process_t *installer,
		resource_account_t *account, process_t *owner, uint32_t fault_point) {
	if(!installer || !account || !owner) return -EINVAL;
	if(fault_point == TEST_ENDPOINT_FAULT_DOMAIN) {
		integration_test_phase4_fault_hit(PHASE4_FAULT_ENDPOINT_DOMAIN);
		return -ENOMEM;
	}
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 1,
		.maximum_queued_inline_bytes = 1,
	};
	endpoint_t *endpoint = NULL;
	int ret = endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
		RESOURCE_QUEUED_MESSAGE_BYTES, &limits, &endpoint);
	if(ret != 0) return ret;
	if(fault_point == TEST_ENDPOINT_FAULT_OWNER_BIND) {
		integration_test_phase4_fault_hit(PHASE4_FAULT_ENDPOINT_OWNER_BIND);
		ret = -ENOMEM;
	} else ret = endpoint_bind_owner(endpoint, owner);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0 && fault_point == TEST_ENDPOINT_FAULT_CAP_INSTALL) {
		integration_test_phase4_fault_hit(PHASE4_FAULT_ENDPOINT_CAP_INSTALL);
		ret = -ENOMEM;
	} else if(ret == 0) ret = capability_install(&installer->capabilities,
		endpoint_kobject(endpoint), ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT, 0,
		&handle);
	if(ret != 0) endpoint_unbind_owner(endpoint);
	if(ret == 0) (void)capability_close(&installer->capabilities, handle);
	endpoint_put(endpoint);
	return ret;
}
#endif

static bool endpoint_section_valid(uint32_t offset, uint32_t length,
		uint32_t descriptor_size, uint32_t fixed_size) {
	if(length == 0) return offset == 0;
	if((offset & 7) || offset < fixed_size) return false;
	return offset <= descriptor_size && length <= descriptor_size - offset;
}

static bool endpoint_sections_overlap(uint32_t first_offset,
		uint32_t first_length, uint32_t second_offset, uint32_t second_length) {
	if(first_length == 0 || second_length == 0) return false;
	return first_offset < second_offset + second_length
		&& second_offset < first_offset + first_length;
}

int64_t endpoint_capability_send_syscall(process_t *process,
		cap_handle_t endpoint_handle, uintptr_t user_descriptor) {
	if(user_descriptor & 7) return -EINVAL;
	syscall_descriptor_header_t header;
	int ret = copy_from_user(&header, (const void *)user_descriptor,
		sizeof(header));
	if(ret != 0) return ret;
	if(header.size < ZERO_EXPERIMENTAL_ENDPOINT_SEND_DESCRIPTOR_SIZE)
		return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.version != ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH)
		return -EABIEPOCH;
	if(header.flags & ~ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT) return -EINVAL;

	uint8_t *snapshot = kmalloc(header.size, 0);
	if(!snapshot) return -ENOMEM;
	ret = copy_from_user(snapshot, (const void *)user_descriptor, header.size);
	if(ret != 0) goto out;
	zero_experimental_endpoint_send_descriptor_t *descriptor = (void *)snapshot;
	if(descriptor->size != header.size || descriptor->version != header.version
			|| descriptor->flags != header.flags || descriptor->reserved0 != 0
			|| descriptor->reserved1 != 0 || descriptor->reserved2 != 0
			|| descriptor->message_flags != 0
			|| descriptor->attachment_count > ENDPOINT_MAX_ATTACHMENTS) {
		ret = -EINVAL;
		goto out;
	}
	bool blocking = descriptor->flags & ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT;
	if(!blocking && (descriptor->deadline_ns != 0
			|| descriptor->wait_token != 0)) {
		ret = -EINVAL;
		goto out;
	}
	uint32_t attachments_length;
	if(__builtin_mul_overflow((uint32_t)descriptor->attachment_count,
			(uint32_t)ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_SIZE,
			&attachments_length)
			|| !endpoint_section_valid(descriptor->attachments_offset,
				attachments_length, descriptor->size,
				ZERO_EXPERIMENTAL_ENDPOINT_SEND_DESCRIPTOR_SIZE)
			|| !endpoint_section_valid(descriptor->inline_offset,
				descriptor->inline_length, descriptor->size,
				ZERO_EXPERIMENTAL_ENDPOINT_SEND_DESCRIPTOR_SIZE)
			|| endpoint_sections_overlap(descriptor->attachments_offset,
				attachments_length, descriptor->inline_offset,
				descriptor->inline_length)) {
		ret = -EINVAL;
		goto out;
	}

	capability_batch_item_t items[ENDPOINT_MAX_ATTACHMENTS];
	for(uint32_t i = 0; i < descriptor->attachment_count; i++) {
		zero_experimental_endpoint_attachment_t *attachment = (void *)(snapshot
			+ descriptor->attachments_offset
			+ i * ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_SIZE);
		if(attachment->reserved != 0
				|| (attachment->expected_object_type != 0
					&& attachment->expected_object_type
						!= KOBJECT_TYPE_MEMORY_SLICE)
				|| (attachment->operation
					!= ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_COPY
					&& attachment->operation
						!= ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_MOVE)) {
			ret = -EINVAL;
			goto out;
		}
		items[i] = (capability_batch_item_t) {
			.source = attachment->source,
			.rights = attachment->rights,
			.flags = attachment->capability_flags,
			.mode = attachment->operation
				== ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_COPY
				? CAP_BATCH_COPY : CAP_BATCH_MOVE,
		};
	}

	endpoint_t *endpoint = NULL;
	ret = endpoint_capability_lookup(process, endpoint_handle,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND, false, &endpoint);
	wait_token_object_t *token = NULL;
	endpoint_message_header_t message_header = {
		.transaction_tag = descriptor->transaction_tag,
		.user_cookie = descriptor->user_cookie,
		.opcode = descriptor->opcode,
		.flags = descriptor->message_flags,
	};
	const void *payload = descriptor->inline_length == 0 ? NULL
		: snapshot + descriptor->inline_offset;
	capability_authority_ref_t frozen[ENDPOINT_MAX_ATTACHMENTS] = {0};
	bool authorities_frozen = false;
	while(ret == 0) {
		cap_escrow_t *escrow = NULL;
		uint64_t slice_bytes = 0;
		if(descriptor->attachment_count != 0) {
			ret = cap_escrow_prepare(&process->capabilities, items,
				descriptor->attachment_count, &escrow);
			if(ret != 0 && authorities_frozen) {
				for(uint32_t i = 0; i < descriptor->attachment_count; i++) {
					int frozen_ret = capability_authority_validate_frozen(
						&process->capabilities, items[i].source, &frozen[i]);
					if(frozen_ret != 0) {
						ret = frozen_ret;
						break;
					}
				}
			}
			if(ret == 0 && authorities_frozen) {
				for(uint32_t i = 0; i < descriptor->attachment_count; i++) {
					capability_authority_ref_t current = {0};
					int acquire_ret = cap_escrow_item_authority_acquire(escrow,
						i, &current);
					if(acquire_ret != 0 || current.object != frozen[i].object
							|| current.incarnation != frozen[i].incarnation) {
						capability_authority_ref_release(&current);
						ret = -EKEYREVOKED;
						break;
					}
					capability_authority_ref_release(&current);
				}
			}
			if(ret == 0) ret = endpoint_syscall_escrow_slice_bytes(escrow,
				&slice_bytes);
			if(ret == 0 && !authorities_frozen) {
				ret = endpoint_syscall_freeze_authorities(escrow, frozen);
				authorities_frozen = ret == 0;
			}
		}
		if(ret == 0 && descriptor->attachment_count != 0)
			ret = endpoint_send_prepared(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &message_header, payload,
				descriptor->inline_length, &escrow);
		else if(ret == 0)
			ret = endpoint_send(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &message_header, payload,
				descriptor->inline_length);
		if(escrow) {
			cap_escrow_cleanup_t cleanup = {0};
			cap_escrow_abort(escrow, &cleanup);
			cap_escrow_cleanup_finish(&cleanup);
			cap_escrow_put(escrow);
		}
		if(ret != -EAGAIN || !blocking) break;
		if(descriptor->deadline_ns != UINT64_MAX
				&& clocksource_ns() >= descriptor->deadline_ns) {
			ret = -ETIMEDOUT;
			break;
		}
		if(!token && descriptor->wait_token != 0) {
			ret = wait_token_capability_bind(process, descriptor->wait_token,
				&token);
			if(ret != 0) break;
		}
		ret = endpoint_syscall_wait_once(&endpoint, ENDPOINT_WAIT_SEND,
			descriptor->inline_length, descriptor->attachment_count, slice_bytes,
			descriptor->deadline_ns,
			&token, process->resource_account, &snapshot,
			&process->capabilities, items, frozen,
			descriptor->attachment_count);
		if(ret == 0) {
			descriptor = (void *)snapshot;
			payload = descriptor->inline_length == 0 ? NULL
				: snapshot + descriptor->inline_offset;
		}
		if(ret != 0) break;
	}
	if(authorities_frozen) endpoint_syscall_release_authorities(frozen,
		descriptor->attachment_count);
	if(blocking) endpoint_syscall_finish_token(token, ret);
	if(token) wait_token_object_put(token);
	if(endpoint) endpoint_put(endpoint);
out:
	kfree(snapshot);
	return ret;
}

int endpoint_capability_receive_syscall(process_t *process,
		cap_handle_t endpoint_handle, uintptr_t user_descriptor) {
	if(user_descriptor & 7) return -EINVAL;
	syscall_descriptor_header_t header;
	int ret = copy_from_user(&header, (const void *)user_descriptor,
		sizeof(header));
	if(ret != 0) return ret;
	if(header.size < ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE)
		return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.version != ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH)
		return -EABIEPOCH;
	if(header.flags & ~ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT) return -EINVAL;
	uint8_t *snapshot = kmalloc(header.size, 0);
	if(!snapshot) return -ENOMEM;
	ret = copy_from_user(snapshot, (const void *)user_descriptor, header.size);
	if(ret != 0) goto out_snapshot;
	zero_experimental_endpoint_receive_descriptor_t *request = (void *)snapshot;
	if(request->size != header.size || request->version != header.version
			|| request->flags != header.flags) {
		ret = -EINVAL;
		goto out_snapshot;
	}
	if(request->reserved0 != 0 || request->reserved1 != 0
			|| request->reserved2 != 0
			|| request->attachment_capacity > ENDPOINT_MAX_ATTACHMENTS) {
		ret = -EINVAL;
		goto out_snapshot;
	}
	bool blocking = request->flags & ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT;
	if(!blocking && (request->deadline_ns != 0 || request->wait_token != 0)) {
		ret = -EINVAL;
		goto out_snapshot;
	}
	uint32_t attachment_capacity_bytes;
	if(__builtin_mul_overflow((uint32_t)request->attachment_capacity,
			(uint32_t)ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_RESULT_SIZE,
			&attachment_capacity_bytes)
			|| !endpoint_section_valid(request->attachments_offset,
				attachment_capacity_bytes, request->size,
				ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE)
			|| !endpoint_section_valid(request->inline_offset,
				request->inline_capacity, request->size,
				ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE)
			|| endpoint_sections_overlap(request->attachments_offset,
				attachment_capacity_bytes, request->inline_offset,
				request->inline_capacity)) {
		ret = -EINVAL;
		goto out_snapshot;
	}

	endpoint_t *endpoint = NULL;
	ret = endpoint_capability_lookup(process, endpoint_handle,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE, false, &endpoint);
	if(ret != 0) goto out_snapshot;
	wait_token_object_t *token = NULL;
	endpoint_receive_transaction_t transaction;
	endpoint_receive_result_t result;
	while(ret == 0) {
		ret = endpoint_receive_prepare(endpoint, &process->capabilities,
			request->inline_capacity, request->attachment_capacity,
			&transaction, &result);
		if(ret != -EAGAIN || !blocking) break;
		if(request->deadline_ns != UINT64_MAX
				&& clocksource_ns() >= request->deadline_ns) {
			ret = -ETIMEDOUT;
			break;
		}
		if(!token && request->wait_token != 0) {
			ret = wait_token_capability_bind(process, request->wait_token,
				&token);
			if(ret != 0) break;
		}
		ret = endpoint_syscall_wait_once(&endpoint, ENDPOINT_WAIT_RECEIVE,
			0, 0, 0, request->deadline_ns, &token, process->resource_account,
			&snapshot, NULL, NULL, NULL, 0);
		if(ret == 0) request = (void *)snapshot;
		if(ret != 0) break;
	}
	endpoint_put(endpoint);
	if(ret != 0 && ret != -EMSGSIZE) {
		if(blocking) endpoint_syscall_finish_token(token, ret);
		if(token) wait_token_object_put(token);
		goto out_snapshot;
	}
	if(ret == -EMSGSIZE) {
		int operation_ret = ret;
		uint32_t attachment_bytes;
		uint32_t required_size;
		if(__builtin_mul_overflow(result.attachment_count,
				(uint32_t)ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_RESULT_SIZE,
				&attachment_bytes)
				|| __builtin_add_overflow(
					(uint32_t)ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE,
					attachment_bytes, &required_size)
				|| __builtin_add_overflow(required_size, result.payload_length,
					&required_size))
		{
			ret = -EOVERFLOW;
			goto out_receive_token;
		}
		request->inline_length = result.payload_length;
		request->attachment_count = result.attachment_count;
		request->result_flags = 0;
		request->required_size = required_size;
		address_space_user_range_reservation_t reservation = {0};
		ret = address_space_user_range_stabilize(&process->address_space,
			user_descriptor, ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE,
			USER_ACCESS_WRITE, &reservation);
		if(ret != 0) goto out_receive_token;
		ret = copy_to_user((void *)user_descriptor, request,
			ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE);
		address_space_user_range_release(&reservation);
		ret = ret == 0 ? operation_ret : ret;
		goto out_receive_token;
	}
	if(ret != 0) goto out_receive_token;
	zero_experimental_endpoint_receive_descriptor_t *output = (void *)snapshot;
	output->transaction_tag = result.header.transaction_tag;
	output->user_cookie = result.header.user_cookie;
	output->opcode = result.header.opcode;
	output->message_flags = result.header.flags;
	output->inline_length = result.payload_length;
	output->attachment_count = result.attachment_count;
	output->result_flags = 0;
	output->required_size = ZERO_EXPERIMENTAL_ENDPOINT_RECEIVE_DESCRIPTOR_SIZE
		+ result.attachment_count
			* ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_RESULT_SIZE
		+ result.payload_length;
	for(uint32_t i = 0; i < result.attachment_count; i++) {
		zero_experimental_endpoint_attachment_result_t *attachment
			= (void *)(snapshot
			+ request->attachments_offset
			+ i * ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_RESULT_SIZE);
		attachment->handle = result.attachments[i].handle;
		attachment->rights = result.attachments[i].rights;
		attachment->object_type = KOBJECT_TYPE_MEMORY_SLICE;
		attachment->flags = 0;
		attachment->reserved = 0;
	}
	if(result.payload_length != 0)
		memcpy(snapshot + request->inline_offset, result.payload,
			result.payload_length);

	endpoint_receive_output_t output_transaction = {
		.snapshot = snapshot,
		.attachments_offset = request->attachments_offset,
		.attachment_bytes = result.attachment_count
			* ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_RESULT_SIZE,
		.inline_offset = request->inline_offset,
		.inline_length = result.payload_length,
	};
	ret = user_output_transaction_prepare(&output_transaction.transaction,
		&process->address_space, user_descriptor, request->size);
	if(ret != 0) ret = -EFAULT;
	if(ret == 0) ret = endpoint_receive_commit_phased(&transaction,
		endpoint_receive_output_publish, &output_transaction);
	if(ret != 0) endpoint_receive_abort(&transaction);
	user_output_transaction_release(&output_transaction.transaction);
out_receive_token:
	if(blocking) endpoint_syscall_finish_token(token, ret);
	if(token) wait_token_object_put(token);
out_snapshot:
	kfree(snapshot);
	return ret;
}

int endpoint_capability_shutdown(process_t *process,
		cap_handle_t endpoint_handle, uint32_t flags) {
	if(flags == 0 || flags & ~(ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_SEND
			| ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_RECEIVE))
		return -EINVAL;
	endpoint_t *endpoint = NULL;
	int ret = endpoint_capability_lookup(process, endpoint_handle,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN, true, &endpoint);
	if(ret == 0) ret = endpoint_shutdown(endpoint, flags);
	if(endpoint) endpoint_put(endpoint);
	return ret;
}

int endpoint_capability_inspect_syscall(process_t *process,
		cap_handle_t endpoint_handle, uintptr_t user_descriptor) {
	zero_experimental_endpoint_inspect_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_ENDPOINT_INSPECT_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0) return -EINVAL;
	endpoint_t *endpoint = NULL;
	ret = endpoint_capability_lookup(process, endpoint_handle,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT, true, &endpoint);
	endpoint_inspect_t inspect;
	if(ret == 0) ret = endpoint_inspect(endpoint, &inspect);
	if(endpoint) endpoint_put(endpoint);
	if(ret != 0) return ret;
	descriptor.lifecycle = inspect.lifecycle;
	descriptor.state_flags = inspect.state_flags;
	descriptor.queue_count = inspect.queue_count;
	descriptor.queue_depth = inspect.queue_depth;
	descriptor.queued_inline_bytes = inspect.queued_inline_bytes;
	descriptor.queued_slice_bytes = inspect.queued_slice_bytes;
	descriptor.send_waiter_count = inspect.send_waiter_count;
	descriptor.receive_waiter_count = inspect.receive_waiter_count;
	descriptor.state_sequence = inspect.state_sequence;
	return copy_to_user((void *)user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_ENDPOINT_INSPECT_DESCRIPTOR_SIZE);
}
