#include <kernel/waitset_capability.h>

#include <kernel/clocksource.h>
#include <kernel/deadline.h>
#include <kernel/endpoint.h>
#include <kernel/resource_domain.h>
#include <kernel/sched.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_copy.h>
#include <kernel/wait_token_capability.h>
#include <kernel/waitset_private.h>
#include <mm/kmalloc.h>
#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/memutils.h>

typedef struct waitset_execution_context {
	waitset_core_wait_t *wait;
	waitset_private_t *lookup_waitset;
	deadline_node_t deadline;
	capability_dependency_t dependency;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t dependency_participant;
	wait_operation_participant_t token_participant;
	capability_authority_ref_t authority;
	wait_token_object_t *token;
	uint64_t deadline_generation;
	bool deadline_charged;
} waitset_execution_context_t;

static int waitset_lookup(process_t *process, cap_handle_t handle,
		uint64_t rights, waitset_private_t **out_waitset) {
	*out_waitset = NULL;
	kobject_t *object = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_WAITSET, rights, &object);
	if(ret == 0) *out_waitset = waitset_private_from_kobject(object);
	return ret;
}

static void waitset_deadline_detach(wait_operation_participant_t *participant) {
	waitset_execution_context_t *context = container_of(participant,
		waitset_execution_context_t, deadline_participant);
	if(deadline_try_detach(&context->deadline, context->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void waitset_dependency_detach(
		wait_operation_participant_t *participant) {
	waitset_execution_context_t *context = container_of(participant,
		waitset_execution_context_t, dependency_participant);
	if(capability_dependency_try_detach(&context->dependency))
		(void)wait_operation_participant_settle(participant);
}

static void waitset_token_detach(wait_operation_participant_t *participant) {
	waitset_execution_context_t *context = container_of(participant,
		waitset_execution_context_t, token_participant);
	if(wait_token_unlink_operation(&context->token->token,
			waitset_core_wait_operation(context->wait)))
		(void)wait_operation_participant_settle(participant);
}

static void waitset_context_release(void *opaque) {
	waitset_execution_context_t *context = opaque;
	if(context->deadline_charged) {
		wait_operation_t *operation = waitset_core_wait_operation(context->wait);
		if(resource_account_debit(operation->account, RESOURCE_DEADLINES, 1) != 0)
			panic("waitset: deadline charge mismatch");
	}
	if(context->token) wait_token_object_put(context->token);
	capability_authority_ref_release(&context->authority);
	waitset_private_put(context->lookup_waitset);
	kfree(context);
}

static void waitset_dependency_wake(void *opaque, int error) {
	waitset_execution_context_t *context = opaque;
	wait_operation_t *operation = waitset_core_wait_operation(context->wait);
	if(wait_operation_complete(operation, WAIT_RESULT_REVOKED, error))
		(void)sched_wait_operation_wake(operation);
}

static void waitset_deadline_expire(void *opaque, uint64_t generation) {
	waitset_execution_context_t *context = opaque;
	if(context->deadline_generation != generation) return;
	wait_operation_t *operation = waitset_core_wait_operation(context->wait);
	if(wait_operation_complete(operation, WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(operation);
	(void)wait_operation_participant_settle(&context->deadline_participant);
}

static void waitset_context_drain(waitset_execution_context_t *context) {
	wait_operation_participant_t *participants[] = {
		&context->dependency_participant,
		&context->deadline_participant,
		&context->token_participant,
	};
	for(size_t i = 0; i < sizeof(participants) / sizeof(participants[0]); i++) {
		wait_operation_participant_t *participant = participants[i];
		if(atomic_load(&participant->attached, ATOMIC_ACQUIRE) != 0
				&& participant->detach)
			participant->detach(participant);
	}
}

static int waitset_result(wait_result_t result, int32_t detail) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_REVOKED: return detail ? detail : -EKEYREVOKED;
		case WAIT_RESULT_CANCELED:
		case WAIT_RESULT_THREAD_DEATH: return -ECANCELED;
		default: return -ECANCELED;
	}
}

static void waitset_finish_token(wait_token_object_t *token, int ret) {
	if(!token) return;
	wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
		: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
		: ret == -ECANCELED ? WAIT_RESULT_CANCELED
		: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
			? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
	(void)wait_token_object_finish(token, result);
}

int64_t waitset_capability_create_syscall(process_t *process,
		uintptr_t user_descriptor) {
	zero_experimental_wait_waitset_create_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_CREATE_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 || descriptor.reserved1 || descriptor.reserved2
			|| descriptor.capacity == 0
			|| descriptor.capacity > ZERO_EXPERIMENTAL_WAIT_WAITSET_MAX_CAPACITY
			|| descriptor.rights == 0
			|| (descriptor.rights & ~ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_MASK)
			|| (descriptor.capability_flags & ~CAP_ENTRY_REVOCABLE))
		return -EINVAL;
	resource_domain_t *domain = NULL;
	ret = resource_domain_lookup(process, descriptor.resource_domain,
		ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_WAITSET,
		&domain);
	waitset_private_t *waitset = NULL;
	if(ret == 0) ret = waitset_private_create(&domain->account,
		descriptor.capacity, &waitset);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = capability_install(&process->capabilities,
		waitset_private_kobject(waitset), descriptor.rights,
		descriptor.capability_flags, &handle);
	if(waitset) waitset_private_put(waitset);
	if(domain) kobject_put(&domain->object);
	return ret == 0 ? (int64_t)handle : ret;
}

int waitset_capability_add_syscall(process_t *process, cap_handle_t handle,
		uintptr_t user_descriptor) {
	zero_experimental_wait_waitset_add_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_ADD_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 || descriptor.reserved1 || descriptor.reserved2
			|| descriptor.reserved3 || descriptor.reserved4
			|| descriptor.registration_id == 0 || descriptor.source == 0)
		return -EINVAL;
	waitset_private_t *waitset = NULL;
	ret = waitset_lookup(process, handle,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL, &waitset);
	kobject_t *source = NULL;
	capability_authority_ref_t authority = {0};
	uint64_t source_rights = descriptor.source_kind
		== ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_READABLE
			? ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
		: descriptor.source_kind
		== ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_WRITABLE
			? ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND
		: descriptor.source_kind == ZERO_EXPERIMENTAL_WAIT_WAITSET_PROCESS_EXITED
			? ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT : 0;
	kobject_type_t source_type = descriptor.source_kind
		== ZERO_EXPERIMENTAL_WAIT_WAITSET_PROCESS_EXITED
			? KOBJECT_TYPE_PROCESS : KOBJECT_TYPE_ENDPOINT;
	if(ret == 0 && source_rights == 0) ret = -EINVAL;
	if(ret == 0 && descriptor.source_kind
			!= ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_WRITABLE
			&& (descriptor.inline_length || descriptor.attachment_count
				|| descriptor.slice_bytes))
		ret = -EINVAL;
	if(ret == 0) ret = capability_lookup_inspect(&process->capabilities,
		descriptor.source, source_type, source_rights, &source);
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		descriptor.source, &authority);
	if(ret == 0 && source_type == KOBJECT_TYPE_ENDPOINT) {
		endpoint_send_shape_t shape = {
			.inline_length = descriptor.inline_length,
			.attachment_count = descriptor.attachment_count,
			.slice_bytes = descriptor.slice_bytes,
		};
		ret = waitset_private_add_endpoint_authorized(waitset,
			descriptor.registration_id, endpoint_from_kobject(source),
			descriptor.source_kind
				== ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_WRITABLE
					? ENDPOINT_WAIT_SEND : ENDPOINT_WAIT_RECEIVE,
			descriptor.source_kind
				== ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_WRITABLE
					? &shape : NULL,
			&process->capabilities, descriptor.source, &authority);
	} else if(ret == 0) {
		ret = waitset_private_add_process_authorized(waitset,
			descriptor.registration_id,
			container_of(source, process_t, object), &process->capabilities,
			descriptor.source, &authority);
	}
	capability_authority_ref_release(&authority);
	if(source) kobject_put(source);
	if(waitset) waitset_private_put(waitset);
	return ret;
}

int waitset_capability_delete_syscall(process_t *process,
		cap_handle_t handle, uint64_t registration_id) {
	waitset_private_t *waitset = NULL;
	int ret = waitset_lookup(process, handle,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL, &waitset);
	if(ret == 0) ret = waitset_private_remove(waitset, registration_id);
	if(waitset) waitset_private_put(waitset);
	return ret;
}

static int waitset_execute(process_t *process, cap_handle_t handle,
		waitset_private_t **waitset_owner,
		const zero_experimental_wait_waitset_wait_descriptor_t *descriptor,
		waitset_core_wait_t **out_wait) {
	waitset_private_t *waitset = *waitset_owner;
	waitset_core_wait_t *wait = NULL;
	int ret = waitset_private_wait_prepare(waitset, &wait);
	if(ret != 0) return ret;
	wait_operation_t *operation = waitset_core_wait_operation(wait);
	waitset_execution_context_t *context = kmalloc(sizeof(*context), 0);
	if(!context) {
		(void)wait_operation_complete(operation, WAIT_RESULT_CANCELED, -ENOMEM);
		(void)waitset_core_wait_drain_sources(wait);
		(void)waitset_private_wait_end(wait, NULL);
		return -ENOMEM;
	}
	memset(context, 0, sizeof(*context));
	context->wait = wait;
	deadline_node_init(&context->deadline);
	capability_dependency_init(&context->dependency);
	ret = waitset_core_wait_set_context(wait, context, waitset_context_release);
	if(ret != 0) goto abandon;
	context->lookup_waitset = waitset;
	*waitset_owner = NULL;
	ret = capability_authority_ref_acquire(&process->capabilities, handle,
		&context->authority);
	if(ret != 0) goto abandon;
	if(descriptor->wait_token) {
		ret = wait_token_capability_bind(process, descriptor->wait_token,
			&context->token);
		if(ret != 0) goto abandon;
	}
	ret = sched_wait_operation_install_current(operation);
	if(ret != 0) goto abandon;
	ret = wait_operation_participant_attach(operation,
		&context->dependency_participant, waitset_dependency_detach);
	if(ret != 0) goto abandon_association;
	ret = capability_dependency_attach(&process->capabilities, handle,
		&context->authority, waitset_dependency_wake, context,
		&context->dependency);
	if(ret != 0) {
		(void)wait_operation_participant_settle(
			&context->dependency_participant);
		goto abandon_association;
	}
	if(descriptor->deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(operation->account,
			RESOURCE_DEADLINES, 1);
		if(ret != 0) goto abandon_association;
		context->deadline_charged = true;
		context->deadline_generation = 1;
		ret = wait_operation_participant_attach(operation,
			&context->deadline_participant, waitset_deadline_detach);
		if(ret != 0) goto abandon_association;
		ret = deadline_attach(&context->deadline, descriptor->deadline_ns,
			context->deadline_generation, waitset_deadline_expire, context);
		if(ret != 0) {
			(void)wait_operation_participant_settle(
				&context->deadline_participant);
			goto abandon_association;
		}
	}
	if(context->token) {
		ret = wait_operation_participant_attach(operation,
			&context->token_participant, waitset_token_detach);
		if(ret != 0) goto abandon_association;
		ret = wait_token_link_operation(&context->token->token, operation);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&context->token_participant);
			goto abandon_association;
		}
	}
	ret = waitset_private_wait_arm(wait);
	if(ret != 0) goto abandon_association;
	if(sched_wait_operation_block_current(operation)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(operation,
		&detail);
	waitset_context_drain(context);
	(void)waitset_core_wait_drain_sources(wait);
	ret = waitset_result(result, detail);
	waitset_finish_token(context->token, ret);
	*out_wait = wait;
	return ret;

abandon_association:
	(void)sched_wait_operation_abandon(operation);
abandon:
	waitset_finish_token(context->token, ret);
	if(!context->wait) kfree(context);
	else {
		waitset_context_drain(context);
		(void)wait_operation_complete(operation, WAIT_RESULT_CANCELED, ret);
		(void)waitset_core_wait_drain_sources(wait);
		(void)waitset_private_wait_end(wait, NULL);
	}
	return ret;
}

int waitset_capability_wait_syscall(process_t *process, cap_handle_t handle,
		uintptr_t user_descriptor) {
	zero_experimental_wait_waitset_wait_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_NONBLOCK);
	if(ret != 0) return ret;
	bool nonblock = descriptor.flags
		& ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_NONBLOCK;
	if(descriptor.reserved0 || descriptor.reserved1 || descriptor.reserved2
			|| descriptor.record_capacity == 0
			|| descriptor.record_capacity > ZERO_EXPERIMENTAL_WAIT_WAITSET_MAX_CAPACITY
			|| descriptor.records_address == 0
			|| (descriptor.records_address & 7)
			|| (nonblock && (descriptor.deadline_ns || descriptor.wait_token)))
		return -EINVAL;
	waitset_private_t *waitset = NULL;
	ret = waitset_lookup(process, handle,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT, &waitset);
	if(ret != 0) return ret;
	waitset_core_wait_t *wait = NULL;
	if(nonblock) {
		ret = waitset_private_wait_begin(waitset, &wait);
		if(ret == 0 && wait_operation_result(waitset_core_wait_operation(wait),
				NULL) == WAIT_RESULT_NONE)
			(void)wait_operation_complete(waitset_core_wait_operation(wait),
				WAIT_RESULT_CANCELED, 0);
		if(ret == 0)
			(void)waitset_core_wait_drain_sources(wait);
		if(ret == 0) {
			int32_t detail = 0;
			wait_result_t result = wait_operation_result(
				waitset_core_wait_operation(wait), &detail);
			if(result == WAIT_RESULT_REVOKED)
				ret = waitset_result(result, detail);
		}
	} else if(descriptor.deadline_ns != UINT64_MAX
			&& clocksource_ns() >= descriptor.deadline_ns) {
		ret = -ETIMEDOUT;
	} else {
		ret = waitset_execute(process, handle, &waitset, &descriptor, &wait);
	}
	if(ret != 0 && wait) {
		if(nonblock) (void)waitset_private_wait_end(wait, NULL);
		else {
			(void)waitset_private_wait_end_retained(wait, NULL);
			sched_wait_operation_frame_complete(waitset_core_wait_operation(wait));
		}
		wait = NULL;
	}
	if(ret != 0) goto out;
	zero_experimental_wait_waitset_record_t *records = kmalloc(
		descriptor.record_capacity * sizeof(*records), 0);
	if(!records) {
		ret = -ENOMEM;
		goto end;
	}
	waitset_core_record_t core_records[ZERO_EXPERIMENTAL_WAIT_WAITSET_MAX_CAPACITY];
	waitset_core_scan_t scan;
	ret = waitset_private_wait_scan(wait, core_records,
		descriptor.record_capacity, &scan);
	if(ret == 0) {
		for(uint32_t i = 0; i < scan.record_count; i++) records[i] =
			(zero_experimental_wait_waitset_record_t) {
				.registration_id = core_records[i].registration_id,
			};
		descriptor.record_count = scan.record_count;
		descriptor.result_flags = scan.more
			? ZERO_EXPERIMENTAL_WAIT_WAITSET_RESULT_MORE : 0;
		if(nonblock && scan.record_count == 0) ret = -EAGAIN;
	}
	address_space_user_range_reservation_t descriptor_reservation = {0};
	address_space_user_range_reservation_t records_reservation = {0};
	uintptr_t records_end = 0;
	uintptr_t descriptor_end = 0;
	if(__builtin_add_overflow((uintptr_t)descriptor.records_address,
			descriptor.record_count * sizeof(*records), &records_end)
			|| __builtin_add_overflow(user_descriptor,
				ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_DESCRIPTOR_SIZE,
				&descriptor_end))
		ret = -EOVERFLOW;
	uintptr_t descriptor_page_start = user_descriptor & ~MEM_4KMASK;
	uintptr_t descriptor_page_end = (descriptor_end - 1) & ~MEM_4KMASK;
	uintptr_t records_page_start = descriptor.records_address & ~MEM_4KMASK;
	uintptr_t records_page_end = descriptor.record_count
		? (records_end - 1) & ~MEM_4KMASK : records_page_start;
	bool page_gap = records_page_start > descriptor_page_end
		? records_page_start - descriptor_page_end > MEM_4K
		: descriptor_page_start > records_page_end
			&& descriptor_page_start - records_page_end > MEM_4K;
	bool merge_outputs = descriptor.record_count && !page_gap;
	if(ret == 0 && merge_outputs) {
		uintptr_t output_start = user_descriptor < descriptor.records_address
			? user_descriptor : descriptor.records_address;
		uintptr_t output_end = descriptor_end > records_end
			? descriptor_end : records_end;
		ret = address_space_user_range_stabilize(&process->address_space,
			output_start, output_end - output_start,
			USER_ACCESS_WRITE, &descriptor_reservation);
	} else if(ret == 0) {
		ret = address_space_user_range_stabilize(&process->address_space,
			user_descriptor,
			ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_DESCRIPTOR_SIZE,
			USER_ACCESS_WRITE, &descriptor_reservation);
	}
	if(ret == 0 && descriptor.record_count && !merge_outputs)
		ret = address_space_user_range_stabilize(&process->address_space,
			descriptor.records_address, records_end - descriptor.records_address,
			USER_ACCESS_WRITE, &records_reservation);
	if(ret == 0 && descriptor.record_count)
		ret = copy_to_user((void *)(uintptr_t)descriptor.records_address, records,
			descriptor.record_count * sizeof(*records));
	if(ret == 0) ret = copy_to_user((void *)user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_DESCRIPTOR_SIZE);
	address_space_user_range_release(&records_reservation);
	address_space_user_range_release(&descriptor_reservation);
	if(nonblock) {
		if(ret == 0) ret = waitset_private_wait_end(wait, &scan);
		else (void)waitset_private_wait_end(wait, NULL);
	} else {
		if(ret == 0) ret = waitset_private_wait_end_retained(wait, &scan);
		else (void)waitset_private_wait_end_retained(wait, NULL);
		sched_wait_operation_frame_complete(waitset_core_wait_operation(wait));
	}
	wait = NULL;
	kfree(records);
	goto out;

end:
	if(nonblock) (void)waitset_private_wait_end(wait, NULL);
	else {
		(void)waitset_private_wait_end_retained(wait, NULL);
		sched_wait_operation_frame_complete(waitset_core_wait_operation(wait));
	}
out:
	if(waitset) waitset_private_put(waitset);
	return ret;
}
