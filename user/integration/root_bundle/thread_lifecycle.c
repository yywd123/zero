/* 双suspend token阻止首次运行，最后resume放行；EXITED不作为栈可复用或最终回收证明。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/wait.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall thread_lifecycle_main\nud2\n"
    ".global lifecycle_worker_entry\nlifecycle_worker_entry:\ncall lifecycle_worker\nud2\n");
extern void lifecycle_worker_entry(void);
static _Alignas(4096) unsigned char worker_stack[8192];
static unsigned long ran;
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
static long invoke_extended(unsigned long n, unsigned long a, unsigned long b,
                            unsigned long c, unsigned long d, unsigned long e) {
    register unsigned long fourth asm("r10") = d;
    register unsigned long fifth asm("r8") = e;
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(fourth), "r"(fifth)
                 : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
static unsigned long now(void) {
    long value = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (value < 0) finish(149);
    return value;
}
static void yield_before(unsigned long deadline) {
    if (now() >= deadline) finish(149);
    if (invoke(SYSCALL_THREAD_YIELD, 0, 0) != 0) finish(149);
}
void lifecycle_worker(unsigned long argument) {
    __atomic_store_n(&ran, argument == (unsigned long)&ran ? 1 : 2, __ATOMIC_RELEASE);
    for (;;) invoke(SYSCALL_THREAD_YIELD, 0, 0);
}

#define CHILD_CODE UINT64_C(0x4100000)
#define CHILD_STACK UINT64_C(0x4200000)
#define CODE_STAGING UINT64_C(0x4300000)
#define PROGRESS_MAPPING UINT64_C(0x4400000)
#define CHILD_PROGRESS UINT64_C(0x5a17c0de)
static long child_process;
extern const unsigned char lifecycle_child_end[];
/* 复制后只用寄存器与相对跳转；栈底的对齐store发布唯一进展字，不引用root的地址。 */
__attribute__((naked, noinline)) void lifecycle_child(void) {
    asm volatile(
        "mov %%rdi, (%%rsi)\n1:\nmov $%c[yield], %%eax\nint $0x80\njmp 1b\n"
        ".global lifecycle_child_end\nlifecycle_child_end:\n"
        : : [yield] "i" (SYSCALL_THREAD_YIELD) : "memory");
}
static __attribute__((noreturn)) void child_fail(unsigned long status) {
    /* 先请求终止，再有界等待；cleanup不覆盖导致本次失败的原断言。 */
    if (child_process > 0) {
        invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE, child_process, status);
        long time = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
        if (time >= 0) {
            zero_experimental_wait_process_wait_descriptor_t wait = {
                .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
                .deadline_ns = (unsigned long)time + UINT64_C(3000000000),
            };
            invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, child_process, (unsigned long)&wait);
        }
    }
    finish(status);
}
static unsigned long child_now(void) {
    long time = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (time < 0) child_fail(283);
    return (unsigned long)time;
}
static void cross_process_thread_control(unsigned long domain) {
    zero_experimental_construction_process_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE | CAP_RIGHT_CLOSE,
        .audit_cookie = UINT64_C(0x5448524541444354),
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
    };
    child_process = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE, (unsigned long)&create, 0);
    if (child_process < 0) child_fail(280);
    long code = invoke_extended(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
        CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0, 0, 0);
    long stack = invoke_extended(SYSCALL_MEMORY_CREATE, 8192, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0);
    if (code < 0 || stack < 0 || invoke_extended(SYSCALL_MEMORY_MAP, code, CODE_STAGING,
        MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) child_fail(280);
    unsigned long bytes = (unsigned long)lifecycle_child_end - (unsigned long)lifecycle_child;
    if (!bytes || bytes > ZERO_PAGE_SIZE) child_fail(280);
    for (unsigned long i = 0; i < bytes; ++i)
        ((volatile unsigned char *)CODE_STAGING)[i] = ((const unsigned char *)lifecycle_child)[i];
    if (invoke(SYSCALL_MEMORY_PROTECT, code, MEMORY_PROT_READ) != 0
        || invoke_extended(SYSCALL_MEMORY_SEAL, code, 0, ZERO_PAGE_SIZE,
                           MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL, 0) != 0
        || invoke_extended(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                           code, child_process, CHILD_CODE, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0) != 0
        || invoke_extended(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                           stack, child_process, CHILD_STACK, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0
        || invoke_extended(SYSCALL_MEMORY_MAP, stack, PROGRESS_MAPPING, MEMORY_PROT_READ, 0, 0) != 0) child_fail(280);
    unsigned long *progress = (unsigned long *)PROGRESS_MAPPING;
    if (__atomic_load_n(progress, __ATOMIC_ACQUIRE) != 0) child_fail(280);
    zero_experimental_construction_thread_create_request_t request = {
        .size = sizeof(request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = child_process, .instruction_pointer = CHILD_CODE,
        .stack_base = CHILD_STACK, .stack_size = 8192, .stack_pointer = CHILD_STACK + 8192 - 16,
        .initial_argument0 = CHILD_PROGRESS, .initial_argument1 = CHILD_STACK,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT | CAP_RIGHT_CLOSE,
    };
    long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&request, 0);
    if (thread < 0) child_fail(280);
    long first = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND, thread, 0);
    long second = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND, thread, 0);
    if (first <= 0 || second <= 0 || first == second
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, thread, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0)
            != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED
        || __atomic_load_n(progress, __ATOMIC_ACQUIRE) != 0) child_fail(281);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME, thread, first) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0)
            != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED
        || __atomic_load_n(progress, __ATOMIC_ACQUIRE) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME, thread, first) != -SYSCALL_ESTALE
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME, thread, second) != 0) child_fail(282);
    unsigned long deadline = child_now() + UINT64_C(1000000000);
    for (;;) {
        unsigned long observed = __atomic_load_n(progress, __ATOMIC_ACQUIRE);
        if (observed == CHILD_PROGRESS) break;
        if (observed || child_now() >= deadline || invoke(SYSCALL_THREAD_YIELD, 0, 0) != 0) child_fail(283);
    }
    /* 去掉额外观察mapping再终止，保留child栈在target地址空间中的引用。 */
    if (invoke(SYSCALL_MEMORY_UNMAP, stack, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE, thread, 0) != 0) child_fail(284);
    zero_experimental_wait_process_wait_descriptor_t wait = {
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .deadline_ns = child_now() + UINT64_C(3000000000),
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, child_process, (unsigned long)&wait) != 0
        || wait.exit_record.record_size != sizeof(wait.exit_record)
        || wait.exit_record.record_version != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
        || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_LAST_THREAD
        || !(wait.exit_record.flags & ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_LAST_THREAD)
        || !wait.exit_record.process_identity || !wait.exit_record.winning_thread_identity
        || wait.exit_record.audit_cookie != create.audit_cookie) child_fail(285);
    /* WAIT只消费公开退出事实，不是join或最终回收；close也不提升这个保证。 */
    if (invoke(SYSCALL_CAP_CLOSE, thread, 0) != 0 || invoke(SYSCALL_MEMORY_UNMAP, code, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, code, 0) != 0 || invoke(SYSCALL_CAP_CLOSE, stack, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, child_process, 0) != 0) child_fail(286);
    child_process = 0;
}
void thread_lifecycle_main(const zero_experimental_construction_production_bootstrap_t *b,
                           unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->process_self || !b->root_resource_domain) finish(96);
    /* 此地址不在fixture的用户映射中；只检查descriptor输入拒绝，不充当copyout fixup probe。 */
    long pointer_error = -SYSCALL_EFAULT;
#ifdef ZERO_THREAD_POINTER_BAD_EXPECTATION
    pointer_error = -SYSCALL_EINVAL;
#endif
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
               0x500000, 0) != pointer_error) finish(213);
    zero_experimental_construction_thread_create_request_t request = {
        .size = sizeof(request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = b->process_self, .instruction_pointer = (unsigned long)lifecycle_worker_entry,
        .stack_base = (unsigned long)worker_stack, .stack_size = sizeof(worker_stack),
        .stack_pointer = (unsigned long)worker_stack + sizeof(worker_stack) - 16,
        .initial_argument0 = (unsigned long)&ran,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT | CAP_RIGHT_CLOSE,
    };
    request.size = sizeof(request) - 1;
    long short_error = -SYSCALL_EINVAL;
#ifdef ZERO_THREAD_REQUEST_BAD_EXPECTATION
    short_error = -SYSCALL_EFAULT;
#endif
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
               (unsigned long)&request, 0) != short_error) finish(197);
    request.size = sizeof(request);
    request.version = UINT16_MAX;
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
               (unsigned long)&request, 0) != -SYSCALL_EABIEPOCH) finish(198);
    request.version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH;
    request.flags = 1;
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
               (unsigned long)&request, 0) != -SYSCALL_EINVAL) finish(199);
    request.flags = 0;
    long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
                         (unsigned long)&request, 0);
    if (thread < 0) finish(156);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0)
        != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_INERT) finish(157);
    long first = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND, thread, 0);
    long second = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND, thread, 0);
    if (first <= 0 || second <= 0 || first == second) finish(158);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, thread, 0) != 0) finish(159);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0)
        != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED) finish(160);
    if (__atomic_load_n(&ran, __ATOMIC_ACQUIRE) != 0) finish(161);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME, thread, first) != 0) finish(162);
    long expected = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED;
#ifdef ZERO_THREAD_LIFECYCLE_BAD_EXPECTATION
    expected = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_INERT;
#endif
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0) != expected) finish(151);
    if (__atomic_load_n(&ran, __ATOMIC_ACQUIRE) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME, thread, first) != -SYSCALL_ESTALE
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME, thread, second) != 0) finish(152);
    unsigned long deadline = now() + 5000000000;
    while (__atomic_load_n(&ran, __ATOMIC_ACQUIRE) == 0) yield_before(deadline);
    if (__atomic_load_n(&ran, __ATOMIC_ACQUIRE) != 1) finish(153);
    long state = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0);
    if (state != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNABLE
        && state != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNING) finish(153);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE, thread, 0) != 0) finish(154);
    deadline = now() + 5000000000;
    for (;;) {
        state = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, thread, 0);
        if (state == ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_EXITED) break;
        if (state < 0) finish(154);
        yield_before(deadline);
    }
    if (invoke(SYSCALL_CAP_CLOSE, thread, 0) != 0) finish(154);
    cross_process_thread_control(b->root_resource_domain);
    finish(0);
}
