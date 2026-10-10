/* futex.futex_abi 的外置 test init；保留旧 guest 的逐项公共 ABI 断言。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/capability.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall futex_abi_main\nud2\n");
static volatile unsigned char entered;

static long invoke(unsigned long number, unsigned long a, unsigned long b,
                   unsigned long c, unsigned long d, unsigned long e, unsigned long f) {
    register unsigned long r10 asm("r10") = d;
    register unsigned long r8 asm("r8") = e;
    register unsigned long r9 asm("r9") = f;
    asm volatile("int $0x80" : "+a"(number)
                 : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                 : "rcx", "r11", "memory");
    return (long)number;
}

static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0, 0, 0, 0, 0);
    __builtin_trap();
}

void futex_abi_main(const zero_experimental_construction_production_bootstrap_t *b,
                    unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || b->flags || b->reserved0 || b->reserved_authority0)
        finish(96);
    entered = 1;
    volatile uint32_t word = 7;
    unsigned long address = (unsigned long)&word;
    const unsigned long wait = ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT;
    const unsigned long wake = ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE;
    if (invoke(wait, address, 0x100000007UL, 0, -1UL, 0, 0) != -SYSCALL_EINVAL) finish(1);
    if (invoke(wait, address, 7, 1, -1UL, 0, 0) != -SYSCALL_EINVAL) finish(2);
    if (invoke(wait, address, 7, 0, -1UL, 0, 1) != -SYSCALL_EINVAL) finish(3);
    if (invoke(wait, address + 1, 7, 0, -1UL, 0, 0) != -SYSCALL_EINVAL) finish(4);
    /* 高位被截断时，其余合法参数会走mismatch并返回EAGAIN，不进入等待。 */
    if (invoke(wait, address, 8, UINT64_C(0x100000000), -1UL, 0, 0)
        != -SYSCALL_EINVAL) finish(266);
    long sixth_result = invoke(wait, address, 8, 0, -1UL, 0, UINT64_C(0x100000000));
    unsigned char sixth_mismatch;
    asm volatile("cmp %[expected], %[observed]\n"
#ifdef ZERO_FUTEX_ARGUMENT_WIDTH_BAD_EXPECTATION
                 "sete %[mismatch]"
#else
                 "setne %[mismatch]"
#endif
                 : [mismatch] "=qm"(sixth_mismatch)
                 : [observed] "r"(sixth_result), [expected] "r"((long)-SYSCALL_EINVAL)
                 : "cc");
    if (sixth_mismatch) finish(267);
#ifdef ZERO_FUTEX_ABI_BAD_EXPECTATION
    /* 只改 mismatch 返回值的预期，不改输入；5 是旧 guest 对应的断言失败码。 */
    if (invoke(wait, address, 8, 0, -1UL, 0, 0) != -SYSCALL_EINVAL) finish(5);
#else
    if (invoke(wait, address, 8, 0, -1UL, 0, 0) != -SYSCALL_EAGAIN) finish(5);
#endif
    if (invoke(wait, address, 7, 0, 0, 0, 0) != -SYSCALL_ETIMEDOUT) finish(6);
    if (invoke(wake, address, 0, 0, 0, 0, 0) != 0) finish(7);
    if (invoke(wake, address, 0x100000000UL, 0, 0, 0, 0) != -SYSCALL_EINVAL) finish(8);
    if (invoke(wake, 0x10000, 0, 0, 0, 0, 0) != -SYSCALL_EFAULT) finish(9);
    zero_experimental_wait_token_create_descriptor_t cancel_only = {
        .size = sizeof(cancel_only), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .rights = CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
    };
    long restricted_token = invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE,
                                   (unsigned long)&cancel_only, 0, 0, 0, 0, 0);
    if (restricted_token < 0) finish(274);
    /* 合法token缺少BIND；忽略第五参数会走mismatch返回EAGAIN，不会阻塞。 */
    long bind_result = invoke(wait, address, 8, 0, 0, restricted_token, 0);
    unsigned char bind_mismatch;
    asm volatile("cmp %[expected], %[observed]\n"
#ifdef ZERO_FUTEX_TOKEN_RIGHTS_BAD_EXPECTATION
                 "sete %[mismatch]"
#else
                 "setne %[mismatch]"
#endif
                 : [mismatch] "=qm"(bind_mismatch)
                 : [observed] "r"(bind_result), [expected] "r"((long)-SYSCALL_EPERM)
                 : "cc");
    if (bind_mismatch) finish(275);
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL, restricted_token, 0, 0, 0, 0, 0) != 0)
        finish(276);
    if (invoke(SYSCALL_CAP_CLOSE, restricted_token, 0, 0, 0, 0, 0) != 0) finish(277);
    zero_experimental_wait_token_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .rights = CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
    };
    long token = invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE,
                        (unsigned long)&create, 0, 0, 0, 0, 0);
    if (token < 0) finish(10);
    if (invoke(wait, address, 8, 0, -1UL, token, 0) != -SYSCALL_EAGAIN) finish(11);
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL, token, 0, 0, 0, 0, 0) != 0) finish(12);
    if (invoke(wait, address, 7, 0, -1UL, token, 0) != -SYSCALL_ECANCELED) finish(13);
    finish(0);
}
