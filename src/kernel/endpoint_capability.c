#include <kernel/endpoint_capability.h>
#include <kernel/resource_domain.h>

#include <kernel/syscall_descriptor.h>
#include <kernel/user_copy.h>
#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/wait_token_capability.h>

#include <mm/kmalloc.h>
#include <mm/memory_slice.h>

#include <utils/debug.h>
#include <utils/memutils.h>

typedef struct endpoint_syscall_wait {
	endpoint_waiter_t source;
	deadline_node_t deadline;
	capability_dependency_t dependencies[ENDPOINT_MAX_ATTACHMENTS];
	resource_account_t *account;
	thread_t *thread;
	void (*death_cleanup)(void *context);
	void *death_cleanup_context;
	uint64_t generation;
	uint32_t dependency_count;
	volatile int32_t dependency_error;
	volatile uint32_t pending_result;
	bool waiter_charged;
	bool deadline_charged;
} endpoint_syscall_wait_t;

static int endpoint_syscall_wait_charge(endpoint_syscall_wait_t *wait,
		uint64_t deadline_ns) {
	int ret = resource_account_charge(wait->account, PROCESS_RESOURCE_WAITER, 1);
	if(ret != 0) return ret;
	wait->waiter_charged = true;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(wait->account, PROCESS_RESOURCE_DEADLINE, 1);
		if(ret != 0) return ret;
		wait->deadline_charged = true;
	}
	return 0;
}

static void endpoint_syscall_wait_debit(endpoint_syscall_wait_t *wait) {
	if(wait->deadline_charged) {
		if(resource_account_debit(wait->account, PROCESS_RESOURCE_DEADLINE, 1)
				!= 0)
			panic("endpoint: deadline charge mismatch");
		wait->deadline_charged = false;
	}
	if(wait->waiter_charged) {
		if(resource_account_debit(wait->account, PROCESS_RESOURCE_WAITER, 1)
				!= 0)
			panic("endpoint: waiter charge mismatch");
		wait->waiter_charged = false;
	}
}

static void endpoint_syscall_wait_wake(void *context, wait_result_t result) {
	endpoint_syscall_wait_t *wait = context;
	uint32_t none = WAIT_RESULT_NONE;
	(void)atomic_compare_exchange_strong(&wait->pending_result, &none, result,
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE);
	if(sched_wait_win(wait->thread, wait->generation, result))
		(void)sched_wait_wake(wait->thread, wait->generation);
}

static void endpoint_syscall_dependency_wake(void *context, int error) {
	endpoint_syscall_wait_t *wait = context;
	atomic_store(&wait->dependency_error, error, ATOMIC_RELEASE);
	endpoint_syscall_wait_wake(wait, WAIT_RESULT_REVOKED);
}

static void endpoint_syscall_deadline_expire(void *context,
		uint64_t generation) {
	endpoint_syscall_wait_t *wait = context;
	if(wait->generation != generation) return;
	endpoint_syscall_wait_wake(wait, WAIT_RESULT_TIMEOUT);
}

static void endpoint_syscall_wait_cleanup(void *context,
		uint64_t generation) {
	endpoint_syscall_wait_t *wait = context;
	endpoint_waiter_detach(&wait->source);
	(void)deadline_detach(&wait->deadline, generation);
	for(uint32_t i = 0; i < wait->dependency_count; i++)
		capability_dependency_detach(&wait->dependencies[i]);
	endpoint_syscall_wait_debit(wait);
	if(thread_state_load(wait->thread) == THREAD_EXITED && wait->death_cleanup)
		wait->death_cleanup(wait->death_cleanup_context);
}

static int endpoint_syscall_wait_once(endpoint_t *endpoint,
		endpoint_wait_kind_t kind, uint32_t inline_length, uint64_t slice_bytes,
		uint64_t deadline_ns, wait_token_object_t *token,
		resource_account_t *account,
		capability_table_t *source_table, const capability_batch_item_t *items,
		const capability_authority_ref_t *authorities, uint32_t dependency_count,
		void (*death_cleanup)(void *context), void *death_cleanup_context) {
	endpoint_syscall_wait_t wait = {
		.account = account,
		.thread = per_cpu->current_thread,
		.dependency_count = dependency_count,
		.death_cleanup = death_cleanup,
		.death_cleanup_context = death_cleanup_context,
	};
	endpoint_waiter_init(&wait.source);
	deadline_node_init(&wait.deadline);
	for(uint32_t i = 0; i < dependency_count; i++)
		capability_dependency_init(&wait.dependencies[i]);
	int ret = sched_wait_prepare_current(&wait.generation);
	if(ret != 0) return ret;
	ret = endpoint_syscall_wait_charge(&wait, deadline_ns);
	if(ret != 0) goto abort_local;
	uint32_t cleanup = WAIT_CLEANUP_SOURCE;
	if(dependency_count != 0) cleanup |= WAIT_CLEANUP_DEPENDENCY;
	if(deadline_ns != UINT64_MAX) cleanup |= WAIT_CLEANUP_DEADLINE;
	ret = sched_wait_set_cleanup_current(wait.generation, cleanup,
		endpoint_syscall_wait_cleanup, &wait);
	if(ret != 0) goto abort_local;
	if(token) {
		ret = sched_wait_link_token_current(wait.generation, token);
		if(ret != 0) goto abort;
	}
	for(uint32_t i = 0; i < dependency_count; i++) {
		ret = capability_dependency_attach(source_table, items[i].source,
			&authorities[i], endpoint_syscall_dependency_wake, &wait,
			&wait.dependencies[i]);
		if(ret != 0) goto abort;
	}
	ret = endpoint_waiter_attach(endpoint, &wait.source, kind, inline_length,
		slice_bytes, endpoint_syscall_wait_wake, &wait);
	if(ret != 0) goto abort;
	if(deadline_ns != UINT64_MAX) {
		ret = deadline_attach(&wait.deadline, deadline_ns, wait.generation,
			endpoint_syscall_deadline_expire, &wait);
		if(ret != 0) goto abort;
	}
	if(!sched_wait_arm_and_block_locked(wait.generation)) {
		ret = -ECANCELED;
		goto abort;
	}
	wait_result_t pending = atomic_load(&wait.pending_result, ATOMIC_ACQUIRE);
	if(pending != WAIT_RESULT_NONE
			&& sched_wait_win(wait.thread, wait.generation, pending))
		(void)sched_wait_wake(wait.thread, wait.generation);
	sched_yield();
	wait_result_t result = sched_wait_finish_current(wait.generation);
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_CANCELED: return -ECANCELED;
		case WAIT_RESULT_CLOSED: return -EPIPE;
		case WAIT_RESULT_REVOKED:
			ret = atomic_load(&wait.dependency_error, ATOMIC_ACQUIRE);
			return ret ? ret : -EKEYREVOKED;
		case WAIT_RESULT_THREAD_DEATH: return -ECANCELED;
		default: return -ECANCELED;
	}

abort:
	if(!sched_wait_abort_current(wait.generation)) {
		wait_result_t result = sched_wait_finish_current(wait.generation);
		if(result == WAIT_RESULT_CANCELED) return -ECANCELED;
		if(result == WAIT_RESULT_TIMEOUT) return -ETIMEDOUT;
		if(result == WAIT_RESULT_CLOSED) return -EPIPE;
		if(result == WAIT_RESULT_REVOKED) {
			int error = atomic_load(&wait.dependency_error, ATOMIC_ACQUIRE);
			return error ? error : -EKEYREVOKED;
		}
	}
	return ret == 1 ? 0 : ret;

abort_local:
	endpoint_syscall_wait_cleanup(&wait, wait.generation);
	if(!sched_wait_abort_current(wait.generation))
		panic("endpoint: unpublished wait abort lost ownership");
	return ret;
}

#ifdef ZERO_HOST_TEST
int endpoint_test_accounted_wait_attach(endpoint_t *endpoint,
		endpoint_test_accounted_wait_t *wait, resource_account_t *account,
		bool finite_deadline, endpoint_wait_kind_t kind,
		endpoint_wait_wake_t wake, void *wake_context) {
	if(!wait || !account) return -EINVAL;
	memset(wait, 0, sizeof(*wait));
	endpoint_syscall_wait_t *internal = (void *)wait;
	static_assert(sizeof(*internal) <= sizeof(*wait));
	endpoint_waiter_init(&internal->source);
	internal->account = account;
	int ret = endpoint_syscall_wait_charge(internal,
		finite_deadline ? 1 : UINT64_MAX);
	if(ret == 0)
		ret = endpoint_waiter_attach(endpoint, &internal->source, kind, 0, 0,
			wake, wake_context);
	if(ret != 0) endpoint_syscall_wait_cleanup(internal, 0);
	return ret;
}

void endpoint_test_accounted_wait_cleanup(endpoint_test_accounted_wait_t *wait) {
	if(wait) endpoint_syscall_wait_cleanup((void *)wait, 0);
}
#endif

static void endpoint_syscall_finish_token(wait_token_object_t *token, int ret) {
	if(!token) return;
	wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
		: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
		: ret == -ECANCELED ? WAIT_RESULT_CANCELED
		: ret == -EPIPE ? WAIT_RESULT_CLOSED
		: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
			? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
	(void)wait_token_object_finish(token, result);
}

static int endpoint_syscall_transaction_slice_bytes(
		const capability_batch_transaction_t *transaction, uint64_t *out_bytes) {
	uint64_t bytes = 0;
	for(uint32_t i = 0; i < transaction->count; i++) {
		memory_slice_t *slice = container_of(
			transaction->records[i].authority.object, memory_slice_t, object);
		if(slice->length > UINT64_MAX - bytes) return -EOVERFLOW;
		bytes += slice->length;
	}
	*out_bytes = bytes;
	return 0;
}

static int endpoint_syscall_freeze_authorities(
		const capability_batch_transaction_t *transaction,
		capability_authority_ref_t frozen[ENDPOINT_MAX_ATTACHMENTS]) {
	for(uint32_t i = 0; i < transaction->count; i++) {
		frozen[i] = transaction->records[i].authority;
		if(!kobject_try_get(frozen[i].object)) {
			for(uint32_t prior = 0; prior < i; prior++)
				capability_authority_ref_release(&frozen[prior]);
			return -EPIPE;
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
	if(user_descriptor & 7) return -EINVAL;
	syscall_descriptor_header_t header;
	int ret = copy_from_user(&header, (const void *)user_descriptor,
		sizeof(header));
	if(ret != 0) return ret;
	size_t fixed_size;
	if(header.version == 1)
		fixed_size = SYSCALL_ENDPOINT_CREATE_DESCRIPTOR_V1_SIZE;
	else if(header.version == 2)
		fixed_size = SYSCALL_ENDPOINT_CREATE_DESCRIPTOR_V2_SIZE;
	else
		return -EPROTONOSUPPORT;
	if(header.size < fixed_size) return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.flags != 0) return -EINVAL;
	syscall_endpoint_create_descriptor_v2_t snapshot = {0};
	ret = copy_from_user(&snapshot, (const void *)user_descriptor, fixed_size);
	if(ret != 0) return ret;
	syscall_endpoint_create_descriptor_t descriptor = snapshot.v1;
	if(descriptor.size != header.size || descriptor.version != header.version
			|| descriptor.flags != header.flags || descriptor.reserved0 != 0
			|| descriptor.reserved1 != 0
			|| descriptor.reserved2 != 0 || descriptor.rights == 0
			|| (descriptor.rights & ~CAP_RIGHT_ENDPOINT_ALL)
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
	process_t *owner = process;
	resource_account_t *account = process->resource_account;
	if(header.version == 2) {
		if(snapshot.resource_domain == 0) return -EINVAL;
		ret = resource_domain_lookup(process, snapshot.resource_domain,
			CAP_RIGHT_RESOURCE_DOMAIN_CREATE_ENDPOINT, &domain);
		if(ret != 0) return ret;
		account = &domain->account;
		owner = NULL;
		if(snapshot.lifetime_owner_process != 0) {
			ret = process_capability_lookup(process,
				snapshot.lifetime_owner_process,
				CAP_RIGHT_PROCESS_BIND_LIFETIME, &owner);
			if(ret != 0) {
				kobject_put(&domain->object);
				return ret;
			}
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
	if(header.version == 2 && owner) kobject_put(&owner->object);
	if(domain) kobject_put(&domain->object);
	return ret == 0 ? (int64_t)handle : ret;
}

#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>

int endpoint_test_v2_fault_transaction(process_t *installer,
		resource_account_t *account, process_t *owner, uint32_t fault_point) {
	if(!installer || !account || !owner) return -EINVAL;
	if(fault_point == TEST_ENDPOINT_V2_FAULT_DOMAIN) {
		qemu_test_phase4_fault_hit(PHASE4_FAULT_ENDPOINT_DOMAIN);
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
	if(fault_point == TEST_ENDPOINT_V2_FAULT_OWNER_BIND) {
		qemu_test_phase4_fault_hit(PHASE4_FAULT_ENDPOINT_OWNER_BIND);
		ret = -ENOMEM;
	} else ret = endpoint_bind_owner(endpoint, owner);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0 && fault_point == TEST_ENDPOINT_V2_FAULT_CAP_INSTALL) {
		qemu_test_phase4_fault_hit(PHASE4_FAULT_ENDPOINT_CAP_INSTALL);
		ret = -ENOMEM;
	} else if(ret == 0) ret = capability_install(&installer->capabilities,
		endpoint_kobject(endpoint), CAP_RIGHT_ENDPOINT_INSPECT, 0, &handle);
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

typedef struct endpoint_syscall_owners {
	endpoint_t **endpoint;
	wait_token_object_t **token;
	uint8_t **snapshot;
	capability_authority_ref_t *authorities;
	uint32_t authority_count;
	bool *authorities_frozen;
} endpoint_syscall_owners_t;

static void endpoint_syscall_release_owners(void *context) {
	endpoint_syscall_owners_t *owners = context;
	if(!owners) return;
	if(owners->authorities_frozen && *owners->authorities_frozen) {
		endpoint_syscall_release_authorities(owners->authorities,
			owners->authority_count);
		*owners->authorities_frozen = false;
	}
	if(owners->token && *owners->token) {
		wait_token_object_put(*owners->token);
		*owners->token = NULL;
	}
	if(owners->endpoint && *owners->endpoint) {
		endpoint_put(*owners->endpoint);
		*owners->endpoint = NULL;
	}
	if(owners->snapshot && *owners->snapshot) {
		kfree(*owners->snapshot);
		*owners->snapshot = NULL;
	}
}

int64_t endpoint_capability_send_syscall(process_t *process,
		cap_handle_t endpoint_handle, uintptr_t user_descriptor) {
	if(user_descriptor & 7) return -EINVAL;
	syscall_descriptor_header_t header;
	int ret = copy_from_user(&header, (const void *)user_descriptor,
		sizeof(header));
	if(ret != 0) return ret;
	if(header.size < SYSCALL_ENDPOINT_SEND_DESCRIPTOR_V1_SIZE) return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.version != SYSCALL_ABI_VERSION) return -EPROTONOSUPPORT;
	if(header.flags & ~SYSCALL_ENDPOINT_OP_WAIT) return -EINVAL;

	uint8_t *snapshot = kmalloc(header.size, 0);
	if(!snapshot) return -ENOMEM;
	ret = copy_from_user(snapshot, (const void *)user_descriptor, header.size);
	if(ret != 0) goto out;
	syscall_endpoint_send_descriptor_t *descriptor = (void *)snapshot;
	if(descriptor->size != header.size || descriptor->version != header.version
			|| descriptor->flags != header.flags || descriptor->reserved0 != 0
			|| descriptor->reserved1 != 0 || descriptor->reserved2 != 0
			|| descriptor->message_flags != 0
			|| descriptor->attachment_count > ENDPOINT_MAX_ATTACHMENTS) {
		ret = -EINVAL;
		goto out;
	}
	bool blocking = descriptor->flags & SYSCALL_ENDPOINT_OP_WAIT;
	if(!blocking && (descriptor->deadline_ns != 0
			|| descriptor->wait_token != 0)) {
		ret = -EINVAL;
		goto out;
	}
	uint32_t attachments_length;
	if(__builtin_mul_overflow((uint32_t)descriptor->attachment_count,
			(uint32_t)SYSCALL_ENDPOINT_ATTACHMENT_V1_SIZE,
			&attachments_length)
			|| !endpoint_section_valid(descriptor->attachments_offset,
				attachments_length, descriptor->size,
				SYSCALL_ENDPOINT_SEND_DESCRIPTOR_V1_SIZE)
			|| !endpoint_section_valid(descriptor->inline_offset,
				descriptor->inline_length, descriptor->size,
				SYSCALL_ENDPOINT_SEND_DESCRIPTOR_V1_SIZE)
			|| endpoint_sections_overlap(descriptor->attachments_offset,
				attachments_length, descriptor->inline_offset,
				descriptor->inline_length)) {
		ret = -EINVAL;
		goto out;
	}

	capability_batch_item_t items[ENDPOINT_MAX_ATTACHMENTS];
	for(uint32_t i = 0; i < descriptor->attachment_count; i++) {
		syscall_endpoint_attachment_t *attachment = (void *)(snapshot
			+ descriptor->attachments_offset
			+ i * SYSCALL_ENDPOINT_ATTACHMENT_V1_SIZE);
		if(attachment->reserved != 0
				|| (attachment->expected_object_type != 0
					&& attachment->expected_object_type
						!= KOBJECT_TYPE_MEMORY_SLICE)
				|| (attachment->operation != SYSCALL_ENDPOINT_ATTACHMENT_COPY
					&& attachment->operation
						!= SYSCALL_ENDPOINT_ATTACHMENT_MOVE)) {
			ret = -EINVAL;
			goto out;
		}
		items[i] = (capability_batch_item_t) {
			.source = attachment->source,
			.rights = attachment->rights,
			.flags = attachment->capability_flags,
			.mode = attachment->operation == SYSCALL_ENDPOINT_ATTACHMENT_COPY
				? CAP_BATCH_COPY : CAP_BATCH_MOVE,
		};
	}

	endpoint_t *endpoint = NULL;
	ret = endpoint_capability_lookup(process, endpoint_handle,
		CAP_RIGHT_ENDPOINT_SEND, false, &endpoint);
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
	endpoint_syscall_owners_t owners = {
		.endpoint = &endpoint,
		.token = &token,
		.snapshot = &snapshot,
		.authorities = frozen,
		.authority_count = descriptor->attachment_count,
		.authorities_frozen = &authorities_frozen,
	};
	while(ret == 0) {
		capability_batch_transaction_t transaction = {0};
		uint64_t slice_bytes = 0;
		if(descriptor->attachment_count != 0) {
			ret = capability_batch_prepare(&process->capabilities, items,
				descriptor->attachment_count, &transaction);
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
					if(transaction.records[i].authority.object
							!= frozen[i].object
							|| transaction.records[i].authority.incarnation
								!= frozen[i].incarnation) {
						ret = -EKEYREVOKED;
						break;
					}
				}
			}
			if(ret == 0) ret = endpoint_syscall_transaction_slice_bytes(
				&transaction, &slice_bytes);
			if(ret == 0 && !authorities_frozen) {
				ret = endpoint_syscall_freeze_authorities(&transaction, frozen);
				authorities_frozen = ret == 0;
			}
		}
		if(ret == 0 && descriptor->attachment_count != 0)
			ret = endpoint_send_prepared(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &message_header, payload,
				descriptor->inline_length, &transaction);
		else if(ret == 0)
			ret = endpoint_send(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &message_header, payload,
				descriptor->inline_length);
		if(transaction.state == CAP_BATCH_TRANSACTION_PREPARED)
			capability_batch_abort(&transaction);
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
		ret = endpoint_syscall_wait_once(endpoint, ENDPOINT_WAIT_SEND,
			descriptor->inline_length, slice_bytes, descriptor->deadline_ns,
			token, process->resource_account, &process->capabilities, items, frozen,
			descriptor->attachment_count, endpoint_syscall_release_owners, &owners);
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
	if(header.size < SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE) return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.version != SYSCALL_ABI_VERSION) return -EPROTONOSUPPORT;
	if(header.flags & ~SYSCALL_ENDPOINT_OP_WAIT) return -EINVAL;
	uint8_t *snapshot = kmalloc(header.size, 0);
	if(!snapshot) return -ENOMEM;
	ret = copy_from_user(snapshot, (const void *)user_descriptor, header.size);
	if(ret != 0) goto out_snapshot;
	syscall_endpoint_receive_descriptor_t *request = (void *)snapshot;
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
	bool blocking = request->flags & SYSCALL_ENDPOINT_OP_WAIT;
	if(!blocking && (request->deadline_ns != 0 || request->wait_token != 0)) {
		ret = -EINVAL;
		goto out_snapshot;
	}
	uint32_t attachment_capacity_bytes;
	if(__builtin_mul_overflow((uint32_t)request->attachment_capacity,
			(uint32_t)SYSCALL_ENDPOINT_ATTACHMENT_RESULT_V1_SIZE,
			&attachment_capacity_bytes)
			|| !endpoint_section_valid(request->attachments_offset,
				attachment_capacity_bytes, request->size,
				SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE)
			|| !endpoint_section_valid(request->inline_offset,
				request->inline_capacity, request->size,
				SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE)
			|| endpoint_sections_overlap(request->attachments_offset,
				attachment_capacity_bytes, request->inline_offset,
				request->inline_capacity)) {
		ret = -EINVAL;
		goto out_snapshot;
	}

	endpoint_t *endpoint = NULL;
	ret = endpoint_capability_lookup(process, endpoint_handle,
		CAP_RIGHT_ENDPOINT_RECEIVE, false, &endpoint);
	if(ret != 0) goto out_snapshot;
	wait_token_object_t *token = NULL;
	endpoint_syscall_owners_t owners = {
		.endpoint = &endpoint,
		.token = &token,
		.snapshot = &snapshot,
	};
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
		ret = endpoint_syscall_wait_once(endpoint, ENDPOINT_WAIT_RECEIVE,
			0, 0, request->deadline_ns, token, process->resource_account,
			NULL, NULL, NULL, 0, endpoint_syscall_release_owners, &owners);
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
				(uint32_t)SYSCALL_ENDPOINT_ATTACHMENT_RESULT_V1_SIZE,
				&attachment_bytes)
				|| __builtin_add_overflow(
					(uint32_t)SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE,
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
			user_descriptor, SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE,
			USER_ACCESS_WRITE, &reservation);
		if(ret != 0) goto out_receive_token;
		ret = copy_to_user((void *)user_descriptor, request,
			SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE);
		address_space_user_range_release(&reservation);
		ret = ret == 0 ? operation_ret : ret;
		goto out_receive_token;
	}
	if(ret != 0) goto out_receive_token;
	syscall_endpoint_receive_descriptor_t *output = (void *)snapshot;
	output->transaction_tag = result.header.transaction_tag;
	output->user_cookie = result.header.user_cookie;
	output->opcode = result.header.opcode;
	output->message_flags = result.header.flags;
	output->inline_length = result.payload_length;
	output->attachment_count = result.attachment_count;
	output->result_flags = 0;
	output->required_size = SYSCALL_ENDPOINT_RECEIVE_DESCRIPTOR_V1_SIZE
		+ result.attachment_count * SYSCALL_ENDPOINT_ATTACHMENT_RESULT_V1_SIZE
		+ result.payload_length;
	for(uint32_t i = 0; i < result.attachment_count; i++) {
		syscall_endpoint_attachment_result_t *attachment = (void *)(snapshot
			+ request->attachments_offset
			+ i * SYSCALL_ENDPOINT_ATTACHMENT_RESULT_V1_SIZE);
		attachment->handle = result.attachments[i].handle;
		attachment->rights = result.attachments[i].rights;
		attachment->object_type = KOBJECT_TYPE_MEMORY_SLICE;
		attachment->flags = 0;
		attachment->reserved = 0;
	}
	if(result.payload_length != 0)
		memcpy(snapshot + request->inline_offset, result.payload,
			result.payload_length);

	address_space_user_range_reservation_t reservation = {0};
	ret = address_space_user_range_stabilize(&process->address_space,
		user_descriptor, request->size, USER_ACCESS_WRITE, &reservation);
	if(ret == 0)
		ret = copy_to_user((void *)user_descriptor, snapshot, request->size);
	if(ret == 0) ret = endpoint_receive_commit(&transaction);
	if(ret != 0) endpoint_receive_abort(&transaction);
	address_space_user_range_release(&reservation);
out_receive_token:
	if(blocking) endpoint_syscall_finish_token(token, ret);
	if(token) wait_token_object_put(token);
out_snapshot:
	kfree(snapshot);
	return ret;
}

int endpoint_capability_shutdown(process_t *process,
		cap_handle_t endpoint_handle, uint32_t flags) {
	if(flags == 0 || flags & ~(SYSCALL_ENDPOINT_SHUTDOWN_SEND
			| SYSCALL_ENDPOINT_SHUTDOWN_RECEIVE))
		return -EINVAL;
	endpoint_t *endpoint = NULL;
	int ret = endpoint_capability_lookup(process, endpoint_handle,
		CAP_RIGHT_ENDPOINT_SHUTDOWN, true, &endpoint);
	if(ret == 0) ret = endpoint_shutdown(endpoint, flags);
	if(endpoint) endpoint_put(endpoint);
	return ret;
}

int endpoint_capability_inspect_syscall(process_t *process,
		cap_handle_t endpoint_handle, uintptr_t user_descriptor) {
	syscall_endpoint_inspect_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_ENDPOINT_INSPECT_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0) return -EINVAL;
	endpoint_t *endpoint = NULL;
	ret = endpoint_capability_lookup(process, endpoint_handle,
		CAP_RIGHT_ENDPOINT_INSPECT, true, &endpoint);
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
		SYSCALL_ENDPOINT_INSPECT_DESCRIPTOR_V1_SIZE);
}
