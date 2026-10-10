/* 公开Call/Completion的请求、回复、重试与终态记录。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/call.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall call_completion_main\nud2\n");
typedef struct {
    zero_experimental_call_receive_descriptor_t descriptor;
    unsigned char bytes[8];
} receive_packet_t;
typedef struct {
    zero_experimental_call_completion_read_descriptor_t descriptor;
    unsigned char bytes[8];
} completion_packet_t;
static const receive_packet_t receive_readonly = {
    .descriptor = {
        .size = sizeof(receive_packet_t), .version = ZERO_EXPERIMENTAL_CALL_ABI_EPOCH,
        .inline_capacity = 4, .inline_offset = offsetof(receive_packet_t, bytes),
    },
};
static const completion_packet_t completion_readonly = {
    .descriptor = {
        .size = sizeof(completion_packet_t), .version = ZERO_EXPERIMENTAL_CALL_ABI_EPOCH,
        .inline_capacity = 2, .inline_offset = offsetof(completion_packet_t, bytes),
    },
};
/* descriptor从页尾32字节处开始，copyout必须覆盖两张可写页。 */
static struct {
    unsigned char prefix[4096 - 32];
    receive_packet_t packet;
} receive_pages __attribute__((aligned(4096)));
static_assert(offsetof(typeof(receive_pages), packet) == 4096 - 32);
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
void call_completion_main(const zero_experimental_construction_production_bootstrap_t *b,
                          unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    zero_experimental_endpoint_create_descriptor_t endpoint = {
        .size = sizeof(endpoint), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .queue_depth = 2, .maximum_inline_bytes = 8, .maximum_queued_inline_bytes = 16,
        .rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_SUBMIT
            | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain,
    };
    long source = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE, (unsigned long)&endpoint, 0);
    if (source < 0) finish(97);
    struct {
        zero_experimental_call_submit_descriptor_t descriptor;
        unsigned char bytes[8];
    } submit = {
        .descriptor = {
            .size = sizeof(submit), .version = ZERO_EXPERIMENTAL_CALL_ABI_EPOCH,
            .deadline_ns = UINT64_MAX, .user_cookie = 0x11223344, .opcode = 0x55,
            .inline_length = 4, .inline_offset = offsetof(typeof(submit), bytes),
        }, .bytes = {'c', 'a', 'l', 'l'},
    };
    long completion = invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_SUBMIT, source, (unsigned long)&submit);
    if (completion < 0) finish(107);
    completion_packet_t result = {
        .descriptor = {
            .size = sizeof(result), .version = ZERO_EXPERIMENTAL_CALL_ABI_EPOCH,
            .inline_capacity = 4, .inline_offset = offsetof(completion_packet_t, bytes),
        },
    };
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ, completion,
               (unsigned long)&result) != -SYSCALL_EAGAIN) finish(107);
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_RECEIVE, source,
               (unsigned long)&receive_readonly) != -SYSCALL_EFAULT) finish(107);
    receive_packet_t *receive = &receive_pages.packet;
    *receive = receive_readonly;
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_RECEIVE, source, (unsigned long)receive) != 0
        || receive->descriptor.user_cookie != 0x11223344 || receive->descriptor.opcode != 0x55
        || receive->descriptor.inline_length != 4
        || receive->bytes[0] != 'c' || receive->bytes[1] != 'a'
        || receive->bytes[2] != 'l' || receive->bytes[3] != 'l') finish(107);
    struct {
        zero_experimental_call_reply_descriptor_t descriptor;
        unsigned char bytes[8];
    } reply = {
        .descriptor = {
            .size = sizeof(reply), .version = ZERO_EXPERIMENTAL_CALL_ABI_EPOCH,
            .status = 77, .inline_length = 2, .inline_offset = offsetof(typeof(reply), bytes),
        }, .bytes = {'o', 'k'},
    };
    long reply_handle = receive->descriptor.reply_handle;
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_REPLY, reply_handle, 0) != -SYSCALL_EFAULT
        || invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_REPLY, reply_handle, (unsigned long)&reply) != 0) finish(107);
    result.descriptor.inline_capacity = 2;
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ, completion,
               (unsigned long)&completion_readonly) != -SYSCALL_EFAULT) finish(107);
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ, completion, (unsigned long)&result) != 0
        || result.descriptor.terminal != ZERO_EXPERIMENTAL_CALL_TERMINAL_REPLIED
        || result.descriptor.error != 0 || result.descriptor.inline_length != 2
        || result.bytes[0] != 'o' || result.bytes[1] != 'k') finish(107);
#ifdef ZERO_CALL_COMPLETION_BAD_EXPECTATION
    if (result.descriptor.status != 78) finish(107);
#else
    if (result.descriptor.status != 77) finish(107);
#endif
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ, completion, (unsigned long)&result) != 0
        || result.descriptor.terminal != ZERO_EXPERIMENTAL_CALL_TERMINAL_REPLIED
        || result.descriptor.status != 77 || result.descriptor.error != 0
        || result.descriptor.inline_length != 2 || result.bytes[0] != 'o' || result.bytes[1] != 'k') finish(107);
    if (invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_CANCEL, completion, 0) != -SYSCALL_EALREADY
        || invoke(SYSCALL_CAP_CLOSE, completion, 0) != 0) finish(107);
    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (now < 0) finish(98);
    submit.descriptor.deadline_ns = (unsigned long)now + 20000000;
    submit.descriptor.user_cookie = 0x55667788;
    submit.descriptor.opcode = 0x66;
    completion = invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_SUBMIT, source, (unsigned long)&submit);
    if (completion < 0) finish(107);
    long read;
    do {
        read = invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ, completion, (unsigned long)&result);
        if (read == -SYSCALL_EAGAIN) {
            long clock = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
            if (clock < 0 || (unsigned long)clock > (unsigned long)now + 1000000000) finish(108);
            invoke(SYSCALL_THREAD_YIELD, 0, 0);
        }
    } while (read == -SYSCALL_EAGAIN);
    if (read != 0 || result.descriptor.terminal != ZERO_EXPERIMENTAL_CALL_TERMINAL_TIMED_OUT
        || result.descriptor.error != -SYSCALL_ETIMEDOUT
        || invoke(SYSCALL_CAP_CLOSE, completion, 0) != 0) finish(107);
    submit.descriptor.deadline_ns = UINT64_MAX;
    submit.descriptor.user_cookie = 0x99;
    submit.descriptor.opcode = 0x77;
    completion = invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_SUBMIT, source, (unsigned long)&submit);
    if (completion < 0 || invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_CANCEL, completion, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ, completion, (unsigned long)&result) != 0
        || result.descriptor.terminal != ZERO_EXPERIMENTAL_CALL_TERMINAL_CANCELED
        || result.descriptor.error != -SYSCALL_ECANCELED
        || invoke(SYSCALL_CAP_CLOSE, completion, 0) != 0) finish(107);
    if (invoke(SYSCALL_CAP_CLOSE, source, 0) != 0) finish(99);
    finish(0);
}
