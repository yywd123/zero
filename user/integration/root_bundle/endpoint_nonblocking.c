/* 每次运行分别覆盖带MOVE attachment和纯inline的nonblocking ABI路径。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/memory_slice.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall endpoint_nonblocking_main\nud2\n");
typedef struct {
    zero_experimental_endpoint_receive_descriptor_t descriptor;
    zero_experimental_endpoint_attachment_result_t attachment;
    unsigned char bytes[8];
} receive_packet_t;
static const receive_packet_t receive_readonly = {
    .descriptor = {
        .size = sizeof(receive_packet_t), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .inline_capacity = 4, .attachment_capacity = 1,
        .attachments_offset = offsetof(receive_packet_t, attachment),
        .inline_offset = offsetof(receive_packet_t, bytes),
    },
};
static long invoke(unsigned long n, unsigned long a, unsigned long b, unsigned long c) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return (long)n;
}
static long call(unsigned long n, unsigned long a, unsigned long b) {
    return invoke(n, a, b, 0);
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    call(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
static void close_cap(unsigned long handle) {
    if (call(SYSCALL_CAP_CLOSE, handle, 0) != 0) finish(7);
}
static void run(unsigned long domain, int attachment) {
    long memory = invoke(SYSCALL_MEMORY_CREATE, 4096,
        ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE,
        CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE);
    if (memory < 0) finish(1);
    zero_experimental_memory_slice_create_descriptor_t slice = {
        .size = sizeof(slice), .version = ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH,
        .parent_memory = memory, .length = 4096, .maximum_protections = MEMORY_PROT_READ,
        .capability_flags = CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE,
        .rights = CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE,
    };
    long slice_handle = call(ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE, (unsigned long)&slice, 0);
    if (slice_handle < 0) finish(2);
    if (call(ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE, (unsigned long)&slice + 1, 0) != -SYSCALL_EINVAL) finish(3);
    zero_experimental_wait_token_create_descriptor_t token_create = {
        .size = sizeof(token_create), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .rights = CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
    };
    long token = call(ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE, (unsigned long)&token_create, 0);
    if (token < 0) finish(4);
    if (call(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL, token, 0) != 0) finish(5);
    if (call(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL, token, 0) != -SYSCALL_EALREADY) finish(6);
    close_cap(token);
    zero_experimental_endpoint_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .queue_depth = 1, .maximum_inline_bytes = 8, .maximum_queued_inline_bytes = 8,
        .maximum_attachments = attachment ? 1 : 0,
        .maximum_queued_slice_bytes = attachment ? 4096 : 0,
        .maximum_slice_bytes_per_message = attachment ? 4096 : 0,
        .rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
            | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT | CAP_RIGHT_CLOSE,
        .resource_domain = domain,
    };
    long endpoint = call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE, (unsigned long)&create, 0);
    if (endpoint < 0) finish(7);
    struct {
        zero_experimental_endpoint_send_descriptor_t descriptor;
        zero_experimental_endpoint_attachment_t attachment;
        unsigned char bytes[8];
    } send = {
        .descriptor = {
            .size = sizeof(send), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
            .transaction_tag = 0x1234, .user_cookie = 0x5678, .opcode = 9, .inline_length = 4,
            .attachment_count = attachment ? 1 : 0,
            .attachments_offset = attachment ? offsetof(typeof(send), attachment) : 0,
            .inline_offset = offsetof(typeof(send), bytes),
        },
        .attachment = {
            .source = slice_handle, .rights = CAP_RIGHT_CLOSE,
            .operation = ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_MOVE,
            .expected_object_type = ZERO_ABI_OBJECT_MEMORY_SLICE,
        }, .bytes = {'d', 'a', 't', 'a'},
    };
    if (call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, endpoint, (unsigned long)&send) != 0) finish(8);
    send.descriptor.attachment_count = 0;
    send.descriptor.attachments_offset = 0;
    long full = call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, endpoint, (unsigned long)&send);
#ifdef ZERO_ENDPOINT_NONBLOCKING_BAD_EXPECTATION
    if (full != -SYSCALL_EINVAL) finish(9);
#else
    if (full != -SYSCALL_EAGAIN) finish(9);
#endif
    zero_experimental_endpoint_inspect_descriptor_t inspect = {
        .size = sizeof(inspect), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
    };
    if (call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT, endpoint, (unsigned long)&inspect) != 0) finish(10);
    if (inspect.lifecycle != ZERO_EXPERIMENTAL_ENDPOINT_LIFECYCLE_LIVE) finish(13);
    if (inspect.queue_count != 1) finish(14);
    if (inspect.queue_depth != 1) finish(15);
    if (inspect.queued_inline_bytes != 4) finish(16);
    if (attachment && call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint,
                           (unsigned long)&receive_readonly) != -SYSCALL_EFAULT) finish(19);
    static receive_packet_t receive;
    receive = receive_readonly;
    if (!attachment) {
        receive.descriptor.attachment_capacity = 0;
        receive.descriptor.attachments_offset = 0;
    }
    if (call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive) != 0) finish(17);
    if (receive.descriptor.transaction_tag != 0x1234 || receive.descriptor.user_cookie != 0x5678
        || receive.descriptor.opcode != 9 || receive.descriptor.inline_length != 4
        || receive.bytes[0] != 'd' || receive.bytes[1] != 'a'
        || receive.bytes[2] != 't' || receive.bytes[3] != 'a') finish(18);
    if (attachment) {
        if (receive.descriptor.attachment_count != 1) finish(20);
        if (!receive.attachment.handle) finish(21);
        close_cap(receive.attachment.handle);
    }
    if (call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN, endpoint, ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_SEND) != 0
        || call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN, endpoint, ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_SEND) != 0) finish(11);
    if (call(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT, endpoint, (unsigned long)&inspect) != 0
        || !(inspect.state_flags & ZERO_EXPERIMENTAL_ENDPOINT_STATE_SEND_CLOSED)) finish(12);
    close_cap(endpoint);
    if (!attachment) close_cap(slice_handle);
    close_cap(memory);
}
void endpoint_nonblocking_main(const zero_experimental_construction_production_bootstrap_t *b,
                               unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    run(b->root_resource_domain, 1);
    run(b->root_resource_domain, 0);
    finish(0);
}
