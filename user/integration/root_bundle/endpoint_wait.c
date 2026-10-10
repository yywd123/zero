/* Endpoint WAIT的绝对deadline与receive失败后消息重试。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall endpoint_wait_main\nud2\n");
typedef struct {
    zero_experimental_endpoint_receive_descriptor_t descriptor;
    unsigned char bytes[8];
} receive_packet_t;
static const receive_packet_t receive_readonly = {
    .descriptor = {
        .size = sizeof(receive_packet_t), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT, .deadline_ns = UINT64_MAX,
        .inline_capacity = 8, .inline_offset = offsetof(receive_packet_t, bytes),
    },
};
static receive_packet_t receive;
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
void endpoint_wait_main(const zero_experimental_construction_production_bootstrap_t *b,
                        unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    zero_experimental_endpoint_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .queue_depth = 1, .maximum_inline_bytes = 8, .maximum_queued_inline_bytes = 8,
        .rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND
            | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain,
    };
    long endpoint = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE, (unsigned long)&create, 0);
    if (endpoint < 0) finish(110);
    receive = receive_readonly;
    receive.descriptor.deadline_ns = 0;
    if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive)
        != -SYSCALL_ETIMEDOUT) finish(111);
    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (now < 0) finish(112);
    receive.descriptor.deadline_ns = (unsigned long)now + 20000000;
    long result = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive);
#ifdef ZERO_ENDPOINT_WAIT_BAD_EXPECTATION
    if (result != -SYSCALL_EAGAIN) finish(113);
#else
    if (result != -SYSCALL_ETIMEDOUT) finish(113);
#endif
    long after = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (after < 0 || (unsigned long)after < receive.descriptor.deadline_ns) finish(112);
    struct {
        zero_experimental_endpoint_send_descriptor_t descriptor;
        unsigned char bytes[8];
    } send = {
        .descriptor = {
            .size = sizeof(send), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
            .transaction_tag = 0x1234, .user_cookie = 0x5678, .opcode = 9,
            .inline_length = 4, .inline_offset = offsetof(typeof(send), bytes),
        }, .bytes = {'w', 'a', 'k', 'e'},
    };
    if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, endpoint, (unsigned long)&send) != 0) finish(114);
    receive = receive_readonly;
    receive.descriptor.inline_capacity = 1;
    if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive)
        != -SYSCALL_EMSGSIZE || receive.descriptor.inline_length != 4
        || receive.descriptor.required_size != offsetof(receive_packet_t, bytes) + 4) finish(115);
    if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive_readonly)
        != -SYSCALL_EFAULT) finish(116);
    receive = receive_readonly;
    if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive) != 0
        || receive.descriptor.inline_length != 4
        || receive.bytes[0] != 'w' || receive.bytes[1] != 'a'
        || receive.bytes[2] != 'k' || receive.bytes[3] != 'e') finish(118);
    if (invoke(SYSCALL_CAP_CLOSE, endpoint, 0) != 0) finish(117);
    finish(0);
}
