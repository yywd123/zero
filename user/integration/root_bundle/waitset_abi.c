/* Endpoint readable与Process exited的公共waitset结果测试。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/execution.h>
#include <stddef.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall waitset_abi_main\nud2\n");
/* 两个输出范围相隔一页，不能把中间区间当成连续输出。 */
static struct {
    zero_experimental_wait_waitset_wait_descriptor_t descriptor;
    unsigned char gap[4096];
    zero_experimental_wait_waitset_record_t records[2];
} output __attribute__((aligned(4096)));
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
void waitset_abi_main(const zero_experimental_construction_production_bootstrap_t *b,
                      unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    zero_experimental_endpoint_create_descriptor_t endpoint = {
        .size = sizeof(endpoint), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .queue_depth = 1, .maximum_inline_bytes = 1, .maximum_queued_inline_bytes = 1,
        .rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain,
    };
    long source = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE, (unsigned long)&endpoint, 0);
    if (source < 0) finish(97);
    struct {
        zero_experimental_endpoint_send_descriptor_t descriptor;
        unsigned char payload;
    } send = {
        .descriptor = {
            .size = sizeof(send), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
            .inline_length = 1, .inline_offset = offsetof(typeof(send), payload),
        }, .payload = 'x',
    };
    if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, source, (unsigned long)&send) != 0) finish(97);
    zero_experimental_construction_process_create_descriptor_t process = {
        .size = sizeof(process), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = b->root_resource_domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE | CAP_RIGHT_CLOSE,
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
    };
    long target = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE, (unsigned long)&process, 0);
    if (target < 0) finish(97);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE, target, 23) != 0) finish(97);
    zero_experimental_wait_process_wait_descriptor_t death = {
        .size = sizeof(death), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH, .deadline_ns = UINT64_MAX,
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&death) != 0) finish(97);
    zero_experimental_wait_waitset_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH, .capacity = 2,
        .rights = ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL
            | ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain,
    };
    long waitset = invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_CREATE, (unsigned long)&create, 0);
    if (waitset < 0) finish(106);
    zero_experimental_wait_waitset_add_descriptor_t add = {
        .size = sizeof(add), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .registration_id = 11, .source = source,
        .source_kind = ZERO_EXPERIMENTAL_WAIT_WAITSET_ENDPOINT_READABLE,
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_ADD, waitset, (unsigned long)&add) != 0) finish(106);
    add.registration_id = 22;
    add.source = target;
    add.source_kind = ZERO_EXPERIMENTAL_WAIT_WAITSET_PROCESS_EXITED;
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_ADD, waitset, (unsigned long)&add) != 0) finish(106);
    output.descriptor = (zero_experimental_wait_waitset_wait_descriptor_t){
        .size = sizeof(output.descriptor), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .flags = ZERO_EXPERIMENTAL_WAIT_WAITSET_WAIT_NONBLOCK,
        .records_address = (unsigned long)output.records, .record_capacity = 2,
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_WAIT, waitset, (unsigned long)&output.descriptor) != 0) finish(106);
#ifdef ZERO_WAITSET_ABI_BAD_EXPECTATION
    if (output.descriptor.record_count != 1) finish(106);
#else
    if (output.descriptor.record_count != 2) finish(106);
#endif
    if (output.descriptor.result_flags != 0) finish(106);
    if (!((output.records[0].registration_id == 11 && output.records[1].registration_id == 22)
          || (output.records[0].registration_id == 22 && output.records[1].registration_id == 11))) finish(106);
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_DELETE, waitset, 11) != 0
        || invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_DELETE, waitset, 22) != 0
        || invoke(SYSCALL_CAP_CLOSE, waitset, 0) != 0) finish(106);
    if (invoke(SYSCALL_CAP_CLOSE, target, 0) != 0 || invoke(SYSCALL_CAP_CLOSE, source, 0) != 0) finish(99);
    finish(0);
}
