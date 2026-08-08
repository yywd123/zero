#include <kernel/call_capability.h>

#include <kernel/address_space.h>
#include <kernel/call_completion.h>
#include <kernel/clocksource.h>
#include <kernel/endpoint.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_output_transaction.h>
#include <kernel/user_copy.h>

#include <mm/kmalloc.h>

#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
static call_capability_test_backend_t test_backend;

void call_capability_set_test_backend(
		const call_capability_test_backend_t *backend) {
	test_backend = backend ? *backend : (call_capability_test_backend_t){0};
}
#endif

static void *call_allocate(size_t size) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(size);
#endif
	return kmalloc(size, 0);
}

static void call_free(void *allocation) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(allocation);
		return;
	}
#endif
	kfree(allocation);
}

typedef struct call_receive_output {
	user_output_transaction_t transaction;
	const uint8_t *snapshot;
	uint32_t inline_offset;
	uint32_t inline_length;
} call_receive_output_t;

static void call_receive_output_publish(void *context) {
	call_receive_output_t *output = context;
	user_output_transaction_publish_span(&output->transaction, 0,
		output->snapshot, ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE);
	if(output->inline_length)
		user_output_transaction_publish_span(&output->transaction,
			output->inline_offset, output->snapshot + output->inline_offset,
			output->inline_length);
	user_output_transaction_finalize(&output->transaction);
}

static int call_descriptor_snapshot(uintptr_t user_descriptor,
		uint32_t minimum_size, uint8_t **out_snapshot) {
	*out_snapshot = NULL;
	if(user_descriptor & (alignof(uint64_t) - 1)) return -EINVAL;
	syscall_descriptor_header_t header;
	int ret = copy_from_user(&header, (const void *)user_descriptor,
		sizeof(header));
	if(ret != 0) return ret;
	if(header.size < minimum_size) return -EINVAL;
	if(header.size > SYSCALL_DESCRIPTOR_MAX_SIZE) return -E2BIG;
	if(header.version != ZERO_EXPERIMENTAL_CALL_ABI_EPOCH)
		return -EPROTONOSUPPORT;
	if(header.flags != 0) return -EINVAL;
	uint8_t *snapshot = call_allocate(header.size);
	if(!snapshot) return -ENOMEM;
	ret = copy_from_user(snapshot, (const void *)user_descriptor, header.size);
	if(ret == 0) {
		syscall_descriptor_header_t *copied = (void *)snapshot;
		if(copied->size != header.size || copied->version != header.version
				|| copied->flags != header.flags) ret = -EINVAL;
	}
	if(ret != 0) {
		call_free(snapshot);
		return ret;
	}
	*out_snapshot = snapshot;
	return 0;
}

static bool call_section_valid(uint32_t offset, uint32_t length,
		uint32_t total_size, uint32_t minimum_offset) {
	if(length == 0) return offset == 0;
	if((offset & 7) || offset < minimum_offset || offset > total_size)
		return false;
	return length <= total_size - offset;
}

static int call_endpoint_lookup(process_t *process, cap_handle_t handle,
		uint64_t rights, endpoint_t **out_endpoint) {
	*out_endpoint = NULL;
	kobject_t *object = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_ENDPOINT, rights, &object);
	if(ret == 0) *out_endpoint = endpoint_from_kobject(object);
	return ret;
}

int64_t call_capability_submit_syscall(process_t *process,
		cap_handle_t endpoint_handle, uintptr_t user_descriptor) {
	uint8_t *snapshot = NULL;
	int ret = call_descriptor_snapshot(user_descriptor,
		ZERO_EXPERIMENTAL_CALL_SUBMIT_DESCRIPTOR_SIZE, &snapshot);
	if(ret != 0) return ret;
	zero_experimental_call_submit_descriptor_t *request = (void *)snapshot;
	if(request->reserved0 != 0 || request->reserved1[0] != 0
			|| request->reserved1[1] != 0 || request->request_flags != 0
			|| request->inline_length > ZERO_EXPERIMENTAL_CALL_MAX_INLINE_BYTES
			|| !call_section_valid(request->inline_offset,
				request->inline_length, request->size,
				ZERO_EXPERIMENTAL_CALL_SUBMIT_DESCRIPTOR_SIZE)) {
		call_free(snapshot);
		return -EINVAL;
	}
	if(request->deadline_ns != UINT64_MAX
			&& clocksource_ns() >= request->deadline_ns) {
		call_free(snapshot);
		return -ETIMEDOUT;
	}
	endpoint_t *endpoint = NULL;
	ret = call_endpoint_lookup(process, endpoint_handle,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_SUBMIT, &endpoint);
	call_completion_t *completion = NULL;
	if(ret == 0) ret = call_completion_create(process->resource_account,
		&completion);
	capability_publication_transaction_t publication;
	capability_publication_init(&publication);
	if(ret == 0) ret = capability_publication_add_install(&publication,
		&process->capabilities, call_completion_kobject(completion),
		ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_MASK, 0);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	if(ret == 0) ret = capability_publication_prepare(&publication, installs,
		futures);
	if(ret == 0 && request->deadline_ns != UINT64_MAX)
		ret = call_completion_deadline_reserve(completion, request->deadline_ns);
	if(ret == 0) {
		endpoint_message_header_t header = {
			.user_cookie = request->user_cookie,
			.opcode = request->opcode,
		};
		ret = endpoint_call_submit_prepared(endpoint, process->resource_account,
			RESOURCE_QUEUED_MESSAGE_BYTES, &header,
			request->inline_length ? snapshot + request->inline_offset : NULL,
			request->inline_length, completion, &publication);
	}
	if(ret != 0) {
		capability_publication_abort(&publication, ret < 0 ? ret : -EIO);
		if(completion) (void)call_completion_cancel(completion);
	}
	if(endpoint) endpoint_put(endpoint);
	if(completion) call_completion_put(completion);
	call_free(snapshot);
	return ret == 0 ? (int64_t)installs[0] : ret;
}

int call_capability_receive_syscall(process_t *process,
		cap_handle_t endpoint_handle, uintptr_t user_descriptor) {
	uint8_t *snapshot = NULL;
	int ret = call_descriptor_snapshot(user_descriptor,
		ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE, &snapshot);
	if(ret != 0) return ret;
	zero_experimental_call_receive_descriptor_t *request = (void *)snapshot;
	if(request->reserved0 != 0 || request->reserved1 != 0
			|| request->inline_capacity > ZERO_EXPERIMENTAL_CALL_MAX_INLINE_BYTES
			|| !call_section_valid(request->inline_offset,
				request->inline_capacity, request->size,
				ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE)) {
		call_free(snapshot);
		return -EINVAL;
	}
	endpoint_t *endpoint = NULL;
	ret = call_endpoint_lookup(process, endpoint_handle,
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE, &endpoint);
	endpoint_call_receive_transaction_t transaction = {0};
	endpoint_call_receive_result_t result;
	if(ret == 0) ret = endpoint_call_receive_prepare(endpoint,
		&process->capabilities, request->inline_capacity,
		ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_MASK, CAP_ENTRY_REVOCABLE,
		&transaction, &result);
	if(ret == -EMSGSIZE) {
		request->inline_length = result.payload_length;
		request->required_size = ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE
			+ result.payload_length;
		int copy_ret = copy_to_user((void *)user_descriptor, request,
			ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE);
		if(copy_ret != 0) ret = copy_ret;
	} else if(ret == 0) {
		request->user_cookie = result.header.user_cookie;
		request->reply_handle = result.reply_handle;
		request->opcode = result.header.opcode;
		request->request_flags = 0;
		request->inline_length = result.payload_length;
		request->required_size = ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE
			+ result.payload_length;
		if(result.payload_length)
			memcpy(snapshot + request->inline_offset, result.payload,
				result.payload_length);
		call_receive_output_t output = {
			.snapshot = snapshot,
			.inline_offset = request->inline_offset,
			.inline_length = result.payload_length,
		};
		ret = user_output_transaction_prepare(&output.transaction,
			&process->address_space, user_descriptor, request->size);
		if(ret != 0) ret = -EFAULT;
		if(ret == 0) ret = endpoint_call_receive_bind_server(&transaction, process);
#ifdef ZERO_HOST_TEST
		if(ret == 0 && test_backend.receive_before_commit)
			test_backend.receive_before_commit(process);
#endif
		if(ret == 0)
			ret = endpoint_call_receive_commit_phased(&transaction,
				call_receive_output_publish, &output);
		if(ret != 0) endpoint_call_receive_abort(&transaction);
		user_output_transaction_release(&output.transaction);
	}
	if(endpoint) endpoint_put(endpoint);
	call_free(snapshot);
	return ret;
}

typedef struct call_reply_publish {
	call_completion_t *completion;
	int64_t status;
	const void *bytes;
	uint32_t length;
	bool won;
} call_reply_publish_t;

static void call_reply_commit(void *context) {
	call_reply_publish_t *reply = context;
	reply->won = call_completion_reply(reply->completion, reply->status,
		reply->bytes, reply->length);
}

int call_capability_reply_syscall(process_t *process,
		cap_handle_t reply_handle, uintptr_t user_descriptor) {
	uint8_t *snapshot = NULL;
	int ret = call_descriptor_snapshot(user_descriptor,
		ZERO_EXPERIMENTAL_CALL_REPLY_DESCRIPTOR_SIZE, &snapshot);
	if(ret != 0) return ret;
	zero_experimental_call_reply_descriptor_t *request = (void *)snapshot;
	if(request->reserved0 != 0 || request->reserved1[0] != 0
			|| request->reserved1[1] != 0
			|| request->inline_length > ZERO_EXPERIMENTAL_CALL_MAX_INLINE_BYTES
			|| !call_section_valid(request->inline_offset,
				request->inline_length, request->size,
				ZERO_EXPERIMENTAL_CALL_REPLY_DESCRIPTOR_SIZE)) {
		call_free(snapshot);
		return -EINVAL;
	}
	capability_authority_ref_t authority = {0};
	ret = capability_authority_ref_acquire(&process->capabilities, reply_handle,
		&authority);
	call_completion_t *completion = ret == 0
		? call_completion_from_kobject(authority.object) : NULL;
	if(ret == 0 && !completion) ret = -EINVAL;
	capability_publication_transaction_t publication;
	capability_publication_init(&publication);
	if(ret == 0) ret = capability_publication_add_consume(&publication,
		&process->capabilities, reply_handle, KOBJECT_TYPE_CALL_COMPLETION,
		ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_REPLY, &authority);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	if(ret == 0) ret = capability_publication_prepare(&publication, installs,
		futures);
	capability_authority_ref_release(&authority);
	call_reply_publish_t reply = {
		.completion = completion,
		.status = request->status,
		.bytes = request->inline_length ? snapshot + request->inline_offset : NULL,
		.length = request->inline_length,
	};
	if(ret == 0) ret = capability_publication_commit(&publication,
		call_reply_commit, &reply);
	if(ret != 0) capability_publication_abort(&publication,
		ret < 0 ? ret : -EIO);
	call_free(snapshot);
	return ret == 0 && !reply.won ? -EALREADY : ret;
}

int call_capability_completion_read_syscall(process_t *process,
		cap_handle_t completion_handle, uintptr_t user_descriptor) {
	uint8_t *snapshot = NULL;
	int ret = call_descriptor_snapshot(user_descriptor,
		ZERO_EXPERIMENTAL_CALL_COMPLETION_READ_DESCRIPTOR_SIZE, &snapshot);
	if(ret != 0) return ret;
	zero_experimental_call_completion_read_descriptor_t *request
		= (void *)snapshot;
	if(request->reserved0 != 0 || request->reserved1[0] != 0
			|| request->reserved1[1] != 0
			|| request->inline_capacity > ZERO_EXPERIMENTAL_CALL_MAX_INLINE_BYTES
			|| !call_section_valid(request->inline_offset,
				request->inline_capacity, request->size,
				ZERO_EXPERIMENTAL_CALL_COMPLETION_READ_DESCRIPTOR_SIZE)) {
		call_free(snapshot);
		return -EINVAL;
	}
	kobject_t *object = NULL;
	ret = capability_lookup(&process->capabilities, completion_handle,
		KOBJECT_TYPE_CALL_COMPLETION,
		ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_READ, &object);
	call_completion_record_t record;
	if(ret == 0) ret = call_completion_read(call_completion_from_kobject(object),
		&record);
	if(object) kobject_put(object);
	if(ret != 0) {
		call_free(snapshot);
		return ret;
	}
	request->terminal = record.terminal;
	request->error = record.error;
	request->status = record.status;
	request->inline_length = record.inline_length;
	request->required_size
		= ZERO_EXPERIMENTAL_CALL_COMPLETION_READ_DESCRIPTOR_SIZE
			+ record.inline_length;
	if(record.inline_length > request->inline_capacity) {
		ret = copy_to_user((void *)user_descriptor, request,
			ZERO_EXPERIMENTAL_CALL_COMPLETION_READ_DESCRIPTOR_SIZE);
		if(ret == 0) ret = -EMSGSIZE;
	} else {
		if(record.inline_length)
			memcpy(snapshot + request->inline_offset, record.inline_bytes,
				record.inline_length);
		ret = copy_to_user((void *)user_descriptor, snapshot, request->size);
	}
	call_free(snapshot);
	return ret;
}

int call_capability_cancel_syscall(process_t *process,
		cap_handle_t completion_handle) {
	kobject_t *object = NULL;
	int ret = capability_lookup(&process->capabilities, completion_handle,
		KOBJECT_TYPE_CALL_COMPLETION,
		ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_CANCEL, &object);
	if(ret == 0 && !call_completion_cancel(
			call_completion_from_kobject(object))) ret = -EALREADY;
	if(object) kobject_put(object);
	return ret;
}
