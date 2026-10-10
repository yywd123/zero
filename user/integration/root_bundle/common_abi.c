/* 公共分派、寄存器、时钟与PROCESS_INSPECT的外置测试。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall common_abi_main\nud2\n");
static volatile unsigned char entered;
/* 独立汇编入口先保存C调用者现场，再验证int返回的六个callee-saved寄存器。 */
extern long common_registers_ok(unsigned long number, long expected_result);
asm(".text\n.global common_registers_ok\n.type common_registers_ok,@function\n"
    "common_registers_ok:\n"
    "push %rbx\npush %rbp\npush %r12\npush %r13\npush %r14\npush %r15\npush %rsi\n"
    "mov %rdi, %rax\n"
    "mov $0x11111111, %ebx\nmov $0x22222222, %ebp\n"
    "mov $0x33333333, %r12d\nmov $0x44444444, %r13d\n"
    "mov $0x55555555, %r14d\nmov $0x66666666, %r15d\n"
    "int $0x80\ncmp (%rsp), %rax\njne .Lregister_fail\n"
    "cmp $0x11111111, %rbx\n"
#ifdef ZERO_COMMON_REGISTER_BAD_EXPECTATION
    "je .Lregister_fail\n"
#else
    "jne .Lregister_fail\n"
#endif
    "cmp $0x22222222, %rbp\njne .Lregister_fail\n"
    "cmp $0x33333333, %r12\njne .Lregister_fail\n"
    "cmp $0x44444444, %r13\njne .Lregister_fail\n"
    "cmp $0x55555555, %r14\njne .Lregister_fail\n"
    "cmp $0x66666666, %r15\njne .Lregister_fail\n"
    "xor %eax, %eax\njmp .Lregister_end\n"
    ".Lregister_fail:\nmov $1, %eax\n"
    ".Lregister_end:\nadd $8, %rsp\n"
    "pop %r15\npop %r14\npop %r13\npop %r12\npop %rbp\npop %rbx\nret\n"
    ".size common_registers_ok, .-common_registers_ok\n");
static const zero_experimental_construction_process_inspect_descriptor_t readonly_descriptor = {
    .size = sizeof(readonly_descriptor), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
};
static long invoke(unsigned long n, unsigned long a, unsigned long b, unsigned long c) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0, 0);
    __builtin_trap();
}
static __attribute__((noinline)) unsigned char unallocated_result_bad(long result) {
    unsigned char bad;
    asm volatile("cmpq %2, %1\n"
#ifdef ZERO_COMMON_UNALLOCATED_BAD_EXPECTATION
                 "sete %0"
#else
                 "setne %0"
#endif
                 : "=qm"(bad) : "r"(result), "i"(-SYSCALL_ENOSYS) : "cc");
    return bad;
}
static zero_experimental_construction_process_inspect_descriptor_t descriptor(void) {
    return (zero_experimental_construction_process_inspect_descriptor_t){
        .size = sizeof(readonly_descriptor), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
    };
}
static long inspect(unsigned long handle, const void *d) {
    return invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT, handle, (unsigned long)d, 0);
}
void common_abi_main(const zero_experimental_construction_production_bootstrap_t *b,
                     unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->process_self || !b->root_resource_domain) finish(96);
    entered = 1;
    if (common_registers_ok(22, -SYSCALL_ENOSYS) != 0
        || common_registers_ok(SYSCALL_THREAD_YIELD, 0) != 0) finish(263);
    long first = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0);
    if (first < 0 || invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0) < first) finish(98);
    /* 这些编号只代表当前未分配集合，重新分配时同步迁移测试。 */
    static const unsigned long unallocated[] = {9, 10, 22, 0x7fffffff};
    for (unsigned long i = 0; i < sizeof(unallocated) / sizeof(unallocated[0]); ++i)
        if (unallocated_result_bad(invoke(unallocated[i], b->process_self, 0, 0))) finish(279);
    zero_experimental_construction_process_inspect_descriptor_t d = descriptor();
    if (inspect(b->process_self, &d) != 0
        || d.state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_ACTIVE
        || !d.process_identity) finish(98);
    unsigned long identity = d.process_identity;
    if (inspect(b->process_self, &readonly_descriptor) != -SYSCALL_EFAULT) finish(98);
    d = descriptor();
    if (inspect(b->process_self, &d) != 0 || d.process_identity != identity) finish(98);
    if (inspect(b->process_self, (const unsigned char *)&d + 1) != -SYSCALL_EINVAL) finish(98);
    d = descriptor();
    d.version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH + 1;
    if (inspect(b->process_self, &d) != -SYSCALL_EABIEPOCH) finish(98);
    d = descriptor();
    d.reserved2[0] = 1;
    if (inspect(b->process_self, &d) != -SYSCALL_EINVAL) finish(98);
    long limited = invoke(SYSCALL_CAP_DUPLICATE, b->process_self, CAP_RIGHT_CLOSE, 0);
    if (limited < 0) finish(97);
    d = descriptor();
    if (inspect(limited, &d) != -SYSCALL_EPERM) finish(98);
    zero_experimental_construction_process_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = b->root_resource_domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT | CAP_RIGHT_CLOSE,
        .audit_cookie = UINT64_C(0x434f4d4d4f4e4142),
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
    };
    long child = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE, (unsigned long)&create, 0, 0);
    if (child < 0) finish(97);
    d = descriptor();
    if (inspect(child, &d) != 0 || !d.process_identity
        || d.state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT) finish(98);
#ifdef ZERO_COMMON_ABI_BAD_EXPECTATION
    if (d.audit_cookie != UINT64_C(0x434f4d4d4f4e4143)) finish(98);
#else
    if (d.audit_cookie != UINT64_C(0x434f4d4d4f4e4142)) finish(98);
#endif
    if (invoke(SYSCALL_CAP_CLOSE, child, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, limited, 0, 0) != 0) finish(99);
    finish(0);
}
