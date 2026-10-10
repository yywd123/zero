/* Capability衰减、跨进程内容与target实际消费DERIVE/MOVE handle；不证明满额quota或最终回收。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/wait.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall cap_transfer_main\nud2\n");
static long source, duplicate, target, moving;
static long code, stack;
#define DERIVED_CONTENT UINT64_C(0x1122334455667788)
#define MOVED_CONTENT UINT64_C(0x8877665544332211)
#ifdef ZERO_CAP_TRANSFER_USE_BAD_EXPECTATION
#define MOVED_MAP_ACCEPT "jnz 2f\n"
#else
#define MOVED_MAP_ACCEPT "jz 2f\n"
#endif
extern const unsigned char cap_use_payload_end[];
#ifdef ZERO_CAP_TRANSFER_CONTENT_BAD_EXPECTATION
#define MOVED_CONTENT_REJECT "je 3f\n"
#else
#define MOVED_CONTENT_REJECT "jne 3f\n"
#endif
/* RDI/RSI都是target命名空间中的handle；payload只有相对跳转，不引用root代码或数据。 */
__attribute__((naked, noinline)) void cap_use_payload(void) {
    asm volatile(
        "mov %%rdi, %%r12\nmov %%rsi, %%r13\nmovabs %[derived_content], %%r14\n"
        "mov $0x3100000, %%esi\ncmp %%r14, (%%rsi)\njne 3f\n"
        /* 同object在一个地址空间只允许一份mapping：先用target handle解除父预装mapping。 */
        "mov $%c[unmap], %%eax\nmov %%r12, %%rdi\nint $0x80\ntest %%rax, %%rax\njnz 4f\n"
        "mov $%c[map], %%eax\nmov %%r12, %%rdi\nmov $0x3400000, %%esi\n"
        "mov $%c[read], %%edx\nint $0x80\ntest %%rax, %%rax\njnz 3f\n"
        "cmp %%r14, (%%rsi)\njne 3f\n"
        "mov $%c[map], %%eax\nmov %%r13, %%rdi\nmov $0x3500000, %%esi\n"
        "mov $%c[read], %%edx\nint $0x80\ntest %%rax, %%rax\n"
        MOVED_MAP_ACCEPT "mov $218, %%edi\njmp 5f\n"
        "2:\nmovabs %[moved_content], %%r14\ncmp %%r14, (%%rsi)\n" MOVED_CONTENT_REJECT
        "mov $%c[unmap], %%eax\nmov %%r12, %%rdi\nint $0x80\ntest %%rax, %%rax\njnz 4f\n"
        "mov $%c[unmap], %%eax\nmov %%r13, %%rdi\nint $0x80\ntest %%rax, %%rax\njnz 4f\n"
        "mov $%c[close], %%eax\nmov %%r12, %%rdi\nint $0x80\ntest %%rax, %%rax\njnz 4f\n"
        "mov $%c[close], %%eax\nmov %%r13, %%rdi\nint $0x80\ntest %%rax, %%rax\njnz 4f\n"
        "xor %%edi, %%edi\njmp 5f\n3:\nmov $219, %%edi\njmp 5f\n"
        "4:\nmov $220, %%edi\n5:\nmov $%c[exit], %%eax\nint $0x80\nud2\n"
        ".global cap_use_payload_end\ncap_use_payload_end:\n"
        : : [map] "i" (SYSCALL_MEMORY_MAP), [unmap] "i" (SYSCALL_MEMORY_UNMAP),
            [close] "i" (SYSCALL_CAP_CLOSE), [exit] "i" (SYSCALL_PROCESS_EXIT),
            [read] "i" (MEMORY_PROT_READ), [derived_content] "i" (DERIVED_CONTENT),
            [moved_content] "i" (MOVED_CONTENT)
        : "memory");
}
static long invoke(unsigned long n, unsigned long a, unsigned long b,
                   unsigned long c, unsigned long d, unsigned long e) {
    register unsigned long fourth asm("r10") = d;
    register unsigned long fifth asm("r8") = e;
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(fourth), "r"(fifth)
                 : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0, 0, 0, 0);
    __builtin_trap();
}
void cap_transfer_main(const zero_experimental_construction_production_bootstrap_t *b,
                       unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    const unsigned long reduced = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE;
    source = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                    reduced | CAP_RIGHT_MEMORY_PROTECT, CAP_ENTRY_DELEGATABLE, 0, 0);
    if (source < 0 || invoke(SYSCALL_MEMORY_MAP, source, 0x3000000,
                            MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(142);
    *(volatile unsigned long *)0x3000000 = DERIVED_CONTENT;
    duplicate = invoke(SYSCALL_CAP_DUPLICATE, source, reduced, 0, 0, 0);
    if (duplicate < 0
        || invoke(SYSCALL_MEMORY_PROTECT, duplicate, MEMORY_PROT_READ, 0, 0, 0) != -SYSCALL_EPERM
        || invoke(SYSCALL_CAP_DUPLICATE, duplicate, reduced | CAP_RIGHT_MEMORY_PROTECT,
                  0, 0, 0) != -SYSCALL_EPERM) finish(143);
    long attenuated = invoke(SYSCALL_CAP_DUPLICATE, duplicate,
                             CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0);
    if (attenuated < 0 || invoke(SYSCALL_CAP_CLOSE, attenuated, 0, 0, 0, 0) != 0) finish(143);
    zero_experimental_construction_process_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = b->root_resource_domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
            | CAP_RIGHT_CLOSE,
        .audit_cookie = UINT64_C(0x4341505452414e53),
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
    };
    target = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE,
                    (unsigned long)&create, 0, 0, 0, 0);
    if (target < 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  source, target, 0x3100000, MEMORY_PROT_READ, 0) != 0) finish(145);
    long derived = invoke(SYSCALL_CAP_DERIVE, source, target,
                          CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, ZERO_ABI_OBJECT_MEMORY_OBJECT);
    if (derived < 0 || invoke(SYSCALL_MEMORY_PROTECT, source, MEMORY_PROT_READ, 0, 0, 0) != 0) finish(145);
    moving = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                    CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE,
                    CAP_ENTRY_TRANSFERABLE, 0, 0);
    if (moving < 0 || invoke(SYSCALL_MEMORY_MAP, moving, 0x3600000,
                            MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(144);
    *(volatile unsigned long *)0x3600000 = MOVED_CONTENT;
    if (invoke(SYSCALL_MEMORY_UNMAP, moving, 0, 0, 0, 0) != 0) finish(144);
    long moved = invoke(SYSCALL_CAP_MOVE, moving, target,
                        CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, ZERO_ABI_OBJECT_MEMORY_OBJECT);
    if (moved < 0 || moved == derived) finish(144);
    long expected = -SYSCALL_ESTALE;
#ifdef ZERO_CAP_TRANSFER_BAD_EXPECTATION
    expected = -SYSCALL_EPERM;
#endif
    if (invoke(SYSCALL_CAP_CLOSE, moving, 0, 0, 0, 0) != expected) finish(147);
    code = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                  CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0, 0, 0);
    stack = invoke(SYSCALL_MEMORY_CREATE, 8192, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0);
    if (code < 0 || stack < 0 || invoke(SYSCALL_MEMORY_MAP, code, 0x3700000,
                                       MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(221);
    unsigned long bytes = (unsigned long)cap_use_payload_end - (unsigned long)cap_use_payload;
    if (!bytes || bytes > ZERO_PAGE_SIZE) finish(221);
    for (unsigned long i = 0; i < bytes; ++i)
        ((volatile unsigned char *)0x3700000)[i] = ((const unsigned char *)cap_use_payload)[i];
    if (invoke(SYSCALL_MEMORY_PROTECT, code, MEMORY_PROT_READ, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_SEAL, code, 0, ZERO_PAGE_SIZE, MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  code, target, 0x3800000, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  stack, target, 0x3900000, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0) finish(221);
    zero_experimental_construction_thread_create_request_t thread_request = {
        .size = sizeof(thread_request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = target, .instruction_pointer = 0x3800000,
        .stack_base = 0x3900000, .stack_size = 8192, .stack_pointer = 0x3901ff0,
        .initial_argument0 = derived, .initial_argument1 = moved,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START | CAP_RIGHT_CLOSE,
    };
    long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&thread_request, 0, 0, 0, 0);
    if (thread < 0 || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, thread, 0, 0, 0, 0) != 0) finish(221);
    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0);
    if (now < 0) finish(222);
    zero_experimental_wait_process_wait_descriptor_t wait = {
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .deadline_ns = (unsigned long)now + UINT64_C(5000000000),
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait, 0, 0, 0) != 0
        || wait.exit_record.record_size != sizeof(wait.exit_record)
        || wait.exit_record.record_version != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
        || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
        || wait.exit_record.audit_cookie != create.audit_cookie) finish(222);
    if (wait.exit_record.status != 0) finish((unsigned long)wait.exit_record.status);
    if (invoke(SYSCALL_CAP_CLOSE, thread, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, code, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, code, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, stack, 0, 0, 0, 0) != 0) finish(223);
    if (invoke(SYSCALL_CAP_CLOSE, target, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, duplicate, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, source, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, source, 0, 0, 0, 0) != 0) finish(146);
    finish(0);
}
