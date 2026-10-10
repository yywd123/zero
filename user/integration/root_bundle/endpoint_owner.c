/* 公开绑定owner，观测显式终止或最后线程退出后的receiver及owner-death cause。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/wait.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall endpoint_owner_main\nud2\n");
asm(".text\n.global owner_worker_entry\nowner_worker_entry:\ncall owner_worker\nud2\n");
extern void owner_worker_entry(void);
static unsigned char worker_stack[8192] __attribute__((aligned(4096)));
static long worker_result;
static struct {
    zero_experimental_endpoint_receive_descriptor_t descriptor;
    unsigned char bytes[8];
} receive;
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
#ifdef ZERO_ENDPOINT_OWNER_LAST_THREAD
static long invoke4(unsigned long n, unsigned long a, unsigned long b,
                    unsigned long c, unsigned long d) {
    register unsigned long r10 asm("r10") = d;
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(r10)
                 : "rcx", "r11", "memory");
    return (long)n;
}
extern const unsigned char owner_exit_payload[], owner_exit_payload_end[];
static __attribute__((naked, used)) void owner_exit_code(void) {
    asm volatile(".global owner_exit_payload\nowner_exit_payload:\n"
                 "mov %0, %%eax\nxor %%edi, %%edi\nint $0x80\nud2\n"
                 ".global owner_exit_payload_end\nowner_exit_payload_end:\n"
                 : : "i"(SYSCALL_THREAD_EXIT) : "rax", "rdi", "memory");
}
#endif
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
static unsigned long now(void) {
    long value = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (value < 0) finish(129);
    return value;
}
static void yield_before(unsigned long deadline) {
    if (now() >= deadline) finish(129);
    invoke(SYSCALL_THREAD_YIELD, 0, 0);
}
void owner_worker(unsigned long endpoint, unsigned long unused) {
    (void)unused;
    receive.descriptor = (zero_experimental_endpoint_receive_descriptor_t){
        .size = sizeof(receive), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT, .deadline_ns = UINT64_MAX,
        .inline_capacity = sizeof(receive.bytes), .inline_offset = offsetof(typeof(receive), bytes),
    };
    long result = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint, (unsigned long)&receive);
    __atomic_store_n(&worker_result, result, __ATOMIC_RELEASE);
    invoke(SYSCALL_THREAD_EXIT, 0, 0);
    __builtin_trap();
}
void endpoint_owner_main(const zero_experimental_construction_production_bootstrap_t *b, unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->process_self || !b->root_resource_domain) finish(96);
    zero_experimental_construction_process_create_descriptor_t process = {
        .size = sizeof(process), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = b->root_resource_domain,
        .rights =
#ifdef ZERO_ENDPOINT_OWNER_LAST_THREAD
            ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
#else
            ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
#endif
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME | CAP_RIGHT_CLOSE,
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
        .audit_cookie = UINT64_C(0x4f574e4552455849),
    };
    long owner = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE, (unsigned long)&process, 0);
    if (owner < 0) finish(128);
#ifdef ZERO_ENDPOINT_OWNER_LAST_THREAD
    long code = invoke4(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
        CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0, 0);
    long stack = invoke4(SYSCALL_MEMORY_CREATE, 8192, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0);
    if (code < 0 || stack < 0
        || invoke4(SYSCALL_MEMORY_MAP, code, 0x3000000, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0)
        finish(215);
    unsigned long bytes = (unsigned long)owner_exit_payload_end - (unsigned long)owner_exit_payload;
    if (!bytes || bytes > ZERO_PAGE_SIZE) finish(215);
    for (unsigned long i = 0; i < bytes; ++i)
        ((volatile unsigned char *)0x3000000)[i] = owner_exit_payload[i];
    if (invoke(SYSCALL_MEMORY_PROTECT, code, MEMORY_PROT_READ) != 0
        || invoke4(SYSCALL_MEMORY_SEAL, code, 0, ZERO_PAGE_SIZE, MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL) != 0
        || invoke4(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                   code, owner, 0x3100000, MEMORY_PROT_READ | MEMORY_PROT_EXEC) != 0
        || invoke4(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                   stack, owner, 0x3200000, MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) finish(215);
    zero_experimental_construction_thread_create_request_t owner_request = {
        .size = sizeof(owner_request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = owner, .instruction_pointer = 0x3100000,
        .stack_base = 0x3200000, .stack_size = 8192, .stack_pointer = 0x3201ff0,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START | CAP_RIGHT_CLOSE,
    };
    long owner_thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&owner_request, 0);
    if (owner_thread < 0) finish(215);
#endif
    zero_experimental_endpoint_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
        .queue_depth = 1, .maximum_inline_bytes = 8, .maximum_queued_inline_bytes = 8,
        .rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
            | ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT | CAP_RIGHT_CLOSE,
        .resource_domain = b->root_resource_domain, .lifetime_owner_process = owner,
    };
    long endpoint = invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE, (unsigned long)&create, 0);
    if (endpoint < 0) finish(128);
    __atomic_store_n(&worker_result, -SYSCALL_EAGAIN, __ATOMIC_RELAXED);
    zero_experimental_construction_thread_create_request_t request = {
        .size = sizeof(request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = b->process_self, .instruction_pointer = (unsigned long)owner_worker_entry,
        .stack_base = (unsigned long)worker_stack, .stack_size = sizeof(worker_stack),
        .stack_pointer = (unsigned long)worker_stack + sizeof(worker_stack) - 16,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT | CAP_RIGHT_CLOSE,
        .initial_argument0 = endpoint,
    };
    long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&request, 0);
    if (thread < 0 || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, thread, 0) != 0) finish(128);
    unsigned long deadline = now() + 5000000000;
    zero_experimental_endpoint_inspect_descriptor_t inspect = {
        .size = sizeof(inspect), .version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
    };
    for (;;) {
        if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT, endpoint, (unsigned long)&inspect) != 0) finish(128);
        if (inspect.receive_waiter_count == 1) break;
        yield_before(deadline);
    }
#ifdef ZERO_ENDPOINT_OWNER_LAST_THREAD
    /* 唯一owner线程只在receiver登记之后启动，不以延时猜测等待顺序。 */
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, owner_thread, 0) != 0) finish(215);
    zero_experimental_wait_process_wait_descriptor_t wait = {
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH, .deadline_ns = deadline,
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, owner, (unsigned long)&wait) != 0
        || wait.exit_record.record_size != sizeof(wait.exit_record)
        || wait.exit_record.record_version != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
        || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_LAST_THREAD
        || !(wait.exit_record.flags & ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_LAST_THREAD)
        || !wait.exit_record.process_identity || !wait.exit_record.winning_thread_identity
        || wait.exit_record.audit_cookie != process.audit_cookie) finish(216);
#else
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE, owner, 17) != 0) finish(128);
#endif
    for (;;) {
        long state = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0);
        if (state < 0) finish(128);
        if (state == ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_EXITED) break;
        yield_before(deadline);
    }
    long result = __atomic_load_n(&worker_result, __ATOMIC_ACQUIRE);
#ifdef ZERO_ENDPOINT_OWNER_LAST_THREAD
    const unsigned long result_failure = 214;
#else
    const unsigned long result_failure = 127;
#endif
#ifdef ZERO_ENDPOINT_OWNER_BAD_EXPECTATION
    if (result != -SYSCALL_EPEERDEAD) finish(result_failure);
#else
    if (result != -SYSCALL_EOBJCLOSED) finish(result_failure);
#endif
    /* source detach与线程退出分开观测，计数清空不代表物理资源已回收。 */
    for (;;) {
        if (invoke(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT, endpoint, (unsigned long)&inspect) != 0
            || inspect.queue_count || inspect.lifecycle != ZERO_EXPERIMENTAL_ENDPOINT_LIFECYCLE_DEAD
            || !(inspect.state_flags & ZERO_EXPERIMENTAL_ENDPOINT_STATE_OWNER_DEATH_TRIGGERED)
            || !(inspect.state_flags & ZERO_EXPERIMENTAL_ENDPOINT_STATE_SEND_CLOSED)
            || !(inspect.state_flags & ZERO_EXPERIMENTAL_ENDPOINT_STATE_RECEIVE_CLOSED)) finish(130);
        if (!inspect.send_waiter_count && !inspect.receive_waiter_count) break;
        yield_before(deadline);
    }
#ifdef ZERO_ENDPOINT_OWNER_LAST_THREAD
    if (invoke(SYSCALL_CAP_CLOSE, owner_thread, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, code, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, code, 0) != 0 || invoke(SYSCALL_CAP_CLOSE, stack, 0) != 0) finish(217);
#endif
    if (invoke(SYSCALL_CAP_CLOSE, thread, 0) != 0 || invoke(SYSCALL_CAP_CLOSE, endpoint, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, owner, 0) != 0) finish(131);
    finish(0);
}
