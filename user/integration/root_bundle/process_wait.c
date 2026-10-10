/* process.process_wait 的外置 test init；只以 public ABI 返回值决定退出状态。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall process_wait_main\nud2\n");
/* 保留独立 RW 段，让普通 bundle packer 验证同一映像布局。 */
static volatile unsigned char entered;

static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    register unsigned long number asm("rax") = n;
    asm volatile("int $0x80" : "+a"(number) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)number;
}

static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}

void process_wait_main(const zero_experimental_construction_production_bootstrap_t *b,
                       unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || b->flags || b->reserved0 || b->reserved_authority0
        || !b->process_self || !b->thread_self || !b->root_resource_domain)
        finish(96);
    entered = 1;
    zero_experimental_construction_process_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = b->root_resource_domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT | CAP_RIGHT_CLOSE,
        .audit_cookie = 0x5754494154,
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
    };
    long target = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE,
                         (unsigned long)&create, 0);
    if (target < 0) finish(97);
    zero_experimental_wait_process_wait_descriptor_t wait = {
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK,
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait)
        != -SYSCALL_EAGAIN) finish(98);

    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (now < 0) finish(99);
    wait.flags = 0;
    wait.deadline_ns = (unsigned long)now + 1000000;
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait)
        != -SYSCALL_ETIMEDOUT) finish(100);

    zero_experimental_wait_token_create_descriptor_t token_create = {
        .size = sizeof(token_create), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .rights = CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
    };
    long token = invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE,
                        (unsigned long)&token_create, 0);
    if (token < 0) finish(101);
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL, token, 0) != 0) finish(102);
    wait.deadline_ns = (unsigned long)-1;
    wait.wait_token = token;
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait)
        != -SYSCALL_ECANCELED) finish(103);

    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE, target, 73) != 0)
        finish(104);
    wait.wait_token = 0;
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait) != 0)
        finish(105);
    if (wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED)
        finish(106);
#ifdef ZERO_PROCESS_WAIT_BAD_EXPECTATION
    /* 只破坏旧 case 的 status=73 断言；输入和 Kernel 不变，107 是该断言的失败状态。 */
    if (wait.exit_record.status != 74) finish(107);
#else
    if (wait.exit_record.status != 73) finish(107);
#endif
    unsigned long identity = wait.exit_record.process_identity;
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait) != 0)
        finish(108);
    if (wait.exit_record.process_identity != identity) finish(109);
    finish(0);
}
