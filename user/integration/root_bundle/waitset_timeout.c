/* 空endpoint的waitset绝对deadline超时测试。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall waitset_timeout_main\nud2\n");
static volatile unsigned char entered;
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
void waitset_timeout_main(const zero_experimental_construction_production_bootstrap_t *b,
                          unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    entered = 1;
    zero_experimental_endpoint_create_descriptor_t endpoint = {
        .size = sizeof(endpoint), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .queue_depth = 1, .maximum_inline_bytes = 1, .maximum_queued_inline_bytes = 1,
        .rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain,
    };
    long source = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE, (unsigned long)&endpoint, 0);
    if (source < 0) finish(97);
    zero_experimental_wait_waitset_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH, .capacity = 1,
        .rights = ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL
            | ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain,
    };
    long waitset = invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_CREATE, (unsigned long)&create, 0);
    if (waitset < 0) finish(108);
    zero_experimental_wait_waitset_add_descriptor_t add = {
        .size = sizeof(add), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .registration_id = 33, .source = source,
        .source_kind = ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_READABLE,
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_ADD, waitset, (unsigned long)&add) != 0) finish(108);
    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (now < 0) finish(98);
    zero_experimental_wait_waitset_record_t record = {0};
    zero_experimental_wait_waitset_wait_descriptor_t wait = {
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .deadline_ns = (unsigned long)now + 20000000,
        .records_address = (unsigned long)&record, .record_capacity = 1,
    };
    long result = invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_WAIT, waitset, (unsigned long)&wait);
#ifdef ZERO_WAITSET_TIMEOUT_BAD_EXPECTATION
    if (result != -SYSCALL_EAGAIN) finish(108);
#else
    if (result != -SYSCALL_ETIMEDOUT) finish(108);
#endif
    if (invoke(SYSCALL_CAP_CLOSE, waitset, 0) != 0) finish(108);
    if (invoke(SYSCALL_CAP_CLOSE, source, 0) != 0) finish(99);
    finish(0);
}
