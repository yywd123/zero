/* 通过公开waiter snapshot组织wake/cancel/shutdown，不使用延时猜测发布顺序。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall endpoint_wake_main\nud2\n");
asm(".text\n.global wake_worker_entry\nwake_worker_entry:\ncall wake_worker\nud2\n");
extern void wake_worker_entry(void);
typedef struct {
    zero_experimental_endpoint_receive_descriptor_t descriptor;
    unsigned char bytes[8];
} receive_packet_t;
typedef struct {
    zero_experimental_endpoint_send_descriptor_t descriptor;
    unsigned char bytes[8];
} send_packet_t;
enum { WAKE_RECEIVE, WAKE_SEND, WAKE_CANCEL, WAKE_SHUTDOWN, WAKE_CASE_COUNT };
static unsigned char worker_stacks[WAKE_CASE_COUNT][8192] __attribute__((aligned(4096)));
static receive_packet_t worker_receive;
static long worker_result[WAKE_CASE_COUNT];
static unsigned long cancel_token;
static const send_packet_t send_wait = {
    .descriptor = {
        .size = sizeof(send_packet_t), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT, .deadline_ns = UINT64_MAX,
        .transaction_tag = 0x1234, .user_cookie = 0x5678, .opcode = 9,
        .inline_length = 4, .inline_offset = offsetof(send_packet_t, bytes),
    }, .bytes = {'w', 'a', 'k', 'e'},
};
static const receive_packet_t receive_wait = {
    .descriptor = {
        .size = sizeof(receive_packet_t), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT, .deadline_ns = UINT64_MAX,
        .inline_capacity = 8, .inline_offset = offsetof(receive_packet_t, bytes),
    },
};
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
static unsigned long now(void) {
    long value = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (value < 0) finish(120);
    return value;
}
static void yield_before(unsigned long deadline) {
    if (now() >= deadline) finish(120);
    invoke(SYSCALL_THREAD_YIELD, 0, 0);
}
void wake_worker(unsigned long endpoint, unsigned long mode) {
    long result;
    if (mode == WAKE_SEND) {
        result = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, endpoint, (unsigned long)&send_wait);
    } else {
        worker_receive = receive_wait;
        if (mode == WAKE_CANCEL)
            worker_receive.descriptor.wait_token = __atomic_load_n(&cancel_token, __ATOMIC_ACQUIRE);
        result = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&worker_receive);
    }
    __atomic_store_n(&worker_result[mode], result, __ATOMIC_RELEASE);
    invoke(SYSCALL_THREAD_EXIT, 0, 0);
    __builtin_trap();
}
static void check_payload(const receive_packet_t *packet) {
    if (packet->descriptor.inline_length != 4 || packet->bytes[0] != 'w'
        || packet->bytes[1] != 'a' || packet->bytes[2] != 'k' || packet->bytes[3] != 'e') finish(122);
}
static void run(const zero_experimental_construction_production_bootstrap_t *b, unsigned long mode) {
    int sender = mode == WAKE_SEND;
    zero_experimental_endpoint_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .queue_depth = 1, .maximum_inline_bytes = 8, .maximum_queued_inline_bytes = 8,
        .rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
            | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain,
    };
    long endpoint = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE, (unsigned long)&create, 0);
    if (endpoint < 0) finish(120);
    long token = 0;
    if (mode == WAKE_CANCEL) {
        zero_experimental_wait_token_create_descriptor_t token_create = {
            .size = sizeof(token_create), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
            .rights = CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
        };
        token = invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE, (unsigned long)&token_create, 0);
        if (token < 0) finish(120);
        __atomic_store_n(&cancel_token, token, __ATOMIC_RELEASE);
    }
    send_packet_t send = send_wait;
    send.descriptor.flags = 0;
    send.descriptor.deadline_ns = 0;
    if (sender && invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, endpoint, (unsigned long)&send) != 0) finish(120);
    __atomic_store_n(&worker_result[mode], -SYSCALL_EAGAIN, __ATOMIC_RELAXED);
    zero_experimental_construction_thread_create_request_t request = {
        .size = sizeof(request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = b->process_self, .instruction_pointer = (unsigned long)wake_worker_entry,
        .stack_base = (unsigned long)worker_stacks[mode], .stack_size = sizeof(worker_stacks[mode]),
        .stack_pointer = (unsigned long)worker_stacks[mode] + sizeof(worker_stacks[mode]) - 16,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT | CAP_RIGHT_CLOSE,
        .initial_argument0 = endpoint, .initial_argument1 = mode,
    };
    long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&request, 0);
    if (thread < 0 || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, thread, 0) != 0) finish(120);
    unsigned long deadline = now() + 5000000000;
    zero_experimental_endpoint_inspect_descriptor_t inspect = {
        .size = sizeof(inspect), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
    };
    for (;;) {
        if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT, endpoint, (unsigned long)&inspect) != 0) finish(120);
        if (sender ? inspect.send_waiter_count == 1 : inspect.receive_waiter_count == 1) break;
        yield_before(deadline);
    }
    receive_packet_t receive = receive_wait;
    receive.descriptor.flags = 0;
    receive.descriptor.deadline_ns = 0;
    if (sender) {
        if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive) != 0) finish(120);
        check_payload(&receive);
    } else if (mode == WAKE_CANCEL) {
        if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL, token, 0) != 0) finish(120);
    } else if (mode == WAKE_SHUTDOWN) {
        if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN, endpoint,
                   ZERO_EXPERIMENTAL_ENDPOINT_SHUTDOWN_SEND) != 0) finish(120);
    } else if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, endpoint, (unsigned long)&send) != 0) finish(120);
    for (;;) {
        long state = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0);
        if (state < 0) finish(120);
        if (state == ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_EXITED) break;
        yield_before(deadline);
    }
    long result = __atomic_load_n(&worker_result[mode], __ATOMIC_ACQUIRE);
    if (mode == WAKE_CANCEL) {
#ifdef ZERO_ENDPOINT_WAKE_CANCEL_BAD_EXPECTATION
        if (result != -SYSCALL_ETIMEDOUT) finish(125);
#else
        if (result != -SYSCALL_ECANCELED) finish(125);
#endif
    } else if (mode == WAKE_SHUTDOWN) {
#ifdef ZERO_ENDPOINT_WAKE_SHUTDOWN_BAD_EXPECTATION
        if (result != -SYSCALL_EPEERDEAD) finish(126);
#else
        if (result != -SYSCALL_EOBJCLOSED) finish(126);
#endif
    } else if (result != 0) finish(120);
    if (sender) {
        receive = receive_wait;
        receive.descriptor.flags = 0;
        receive.descriptor.deadline_ns = 0;
        if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive) != 0) finish(120);
        check_payload(&receive);
    } else if (mode == WAKE_RECEIVE) {
#ifdef ZERO_ENDPOINT_WAKE_BAD_EXPECTATION
        if (worker_receive.bytes[0] != 'x') finish(121);
#else
        if (worker_receive.bytes[0] != 'w') finish(121);
#endif
        check_payload(&worker_receive);
    }
    /* terminal结果与source异步detach分开观测，不把EXITED当waiter已经清空。 */
    for (;;) {
        if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT, endpoint, (unsigned long)&inspect) != 0
            || inspect.queue_count
            || (mode == WAKE_SHUTDOWN && !(inspect.state_flags & ZERO_EXPERIMENTAL_ENDPOINT_STATE_SEND_CLOSED))) finish(123);
        if (!inspect.send_waiter_count && !inspect.receive_waiter_count) break;
        yield_before(deadline);
    }
    if (invoke(SYSCALL_CAP_CLOSE, thread, 0) != 0 || invoke(SYSCALL_CAP_CLOSE, endpoint, 0) != 0) finish(124);
    if (mode == WAKE_CANCEL && invoke(SYSCALL_CAP_CLOSE, token, 0) != 0) finish(124);
}
void endpoint_wake_main(const zero_experimental_construction_production_bootstrap_t *b, unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->process_self || !b->root_resource_domain) finish(96);
    /* 每个worker使用独立栈；EXITED快照不作为可以复用旧栈的证明。 */
    run(b, WAKE_RECEIVE);
    run(b, WAKE_SEND);
    run(b, WAKE_CANCEL);
    run(b, WAKE_SHUTDOWN);
    finish(0);
}
