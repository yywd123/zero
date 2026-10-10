/* 退出记录仍可inspect，不授予继续操作已退出进程的authority。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/memory_object.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall process_inspect_main\nud2\n");
static zero_experimental_construction_process_inspect_descriptor_t inspection;
static long invoke(unsigned long n, unsigned long a, unsigned long b) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b) : "rcx", "r11", "memory");
    return (long)n;
}
static long invoke_three(unsigned long n, unsigned long a, unsigned long b, unsigned long c) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return (long)n;
}
static long invoke_four(unsigned long n, unsigned long a, unsigned long b, unsigned long c, unsigned long d) {
    register unsigned long fourth asm("r10") = d;
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(fourth)
                 : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0);
    __builtin_trap();
}
static long inspect(unsigned long handle) {
    inspection = (zero_experimental_construction_process_inspect_descriptor_t){
        .size = sizeof(inspection), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
    };
    return invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT,
                  handle, (unsigned long)&inspection);
}
/* 有效只读descriptor使copy_from_user成功，失败来自后续真实copy_to_user写入。 */
static void inspect_read_only_output(unsigned long handle, unsigned long identity, unsigned long cookie) {
    const unsigned long address = 0x3000000;
    long object = invoke_three(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                              CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_CLOSE, 0);
    if (object < 0 || invoke_three(SYSCALL_MEMORY_MAP, object, address,
                                  MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) finish(230);
    zero_experimental_construction_process_inspect_descriptor_t input = {
        .size = sizeof(input), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
    };
    volatile unsigned char *bytes = (volatile unsigned char *)address;
    for (unsigned long i = 0; i < sizeof(input); ++i)
        bytes[i] = ((const unsigned char *)&input)[i];
    if (invoke(SYSCALL_MEMORY_PROTECT, object, MEMORY_PROT_READ) != 0) finish(230);
    long expected = -SYSCALL_EFAULT;
#ifdef ZERO_PROCESS_INSPECT_COPYOUT_BAD_EXPECTATION
    expected = -SYSCALL_EINVAL;
#endif
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT, handle, address) != expected)
        finish(231);
    for (unsigned long i = 0; i < sizeof(input); ++i)
        if (bytes[i] != ((const unsigned char *)&input)[i]) finish(232);
    if (invoke(SYSCALL_MEMORY_PROTECT, object, MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT, handle, address) != 0)
        finish(233);
    const volatile zero_experimental_construction_process_inspect_descriptor_t *output =
        (const volatile zero_experimental_construction_process_inspect_descriptor_t *)address;
    if (output->state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT
        || output->process_identity != identity || output->audit_cookie != cookie) finish(233);
    if (invoke(SYSCALL_MEMORY_UNMAP, object, 0) != 0 || invoke(SYSCALL_CAP_CLOSE, object, 0) != 0)
        finish(234);
}
/* RX与R的权限组合分开验证；descriptor不执行，只供真实copyout写入恢复路径使用。 */
static void inspect_rx_output(unsigned long handle, unsigned long identity, unsigned long cookie) {
    const unsigned long address = 0x3000000;
    long object = invoke_three(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                              CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
                                  | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0);
    if (object < 0 || invoke_three(SYSCALL_MEMORY_MAP, object, address,
                                  MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) finish(257);
    zero_experimental_construction_process_inspect_descriptor_t input = {
        .size = sizeof(input), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
    };
    volatile unsigned char *bytes = (volatile unsigned char *)address;
    for (unsigned long i = 0; i < sizeof(input); ++i)
        bytes[i] = ((const unsigned char *)&input)[i];
    if (invoke(SYSCALL_MEMORY_PROTECT, object, MEMORY_PROT_READ) != 0
        || invoke_four(SYSCALL_MEMORY_SEAL, object, 0, ZERO_PAGE_SIZE,
                       MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL) != 0
        || invoke(SYSCALL_MEMORY_PROTECT, object, MEMORY_PROT_READ | MEMORY_PROT_EXEC) != 0) finish(258);
    long result = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT, handle, address);
    unsigned char mismatch;
    asm volatile("cmp %[expected], %[result]\n"
#ifdef ZERO_PROCESS_INSPECT_RX_COPYOUT_BAD_EXPECTATION
                 "sete %[mismatch]"
#else
                 "setne %[mismatch]"
#endif
                 : [mismatch] "=q"(mismatch)
                 : [result] "r"(result), [expected] "i"(-SYSCALL_EFAULT) : "cc");
    if (mismatch) finish(259);
    for (unsigned long i = 0; i < sizeof(input); ++i)
        if (bytes[i] != ((const unsigned char *)&input)[i]) finish(260);
    /* RX已封印，成功copyout改用正常可写descriptor，不恢复该对象的WRITE。 */
    if (inspect(handle) != 0 || inspection.state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT
        || inspection.process_identity != identity || inspection.audit_cookie != cookie) finish(260);
    if (invoke(SYSCALL_MEMORY_UNMAP, object, 0) != 0 || invoke(SYSCALL_CAP_CLOSE, object, 0) != 0)
        finish(261);
}
void process_inspect_main(const zero_experimental_construction_production_bootstrap_t *b,
                          unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    zero_experimental_construction_process_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = b->root_resource_domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT | CAP_RIGHT_CLOSE,
        .audit_cookie = UINT64_C(0x494e5350454354),
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
    };
    long target = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE,
                         (unsigned long)&create, 0);
    if (target < 0 || inspect(target) != 0
        || inspection.state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT
        || !inspection.process_identity || inspection.audit_cookie != create.audit_cookie) finish(97);
    unsigned long identity = inspection.process_identity;
    inspect_read_only_output(target, identity, create.audit_cookie);
    inspect_rx_output(target, identity, create.audit_cookie);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE, target, 37) != 0) finish(98);
    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0);
    if (now < 0) finish(99);
    zero_experimental_wait_process_wait_descriptor_t wait = {
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .deadline_ns = (unsigned long)now + 20000000,
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait) != 0
        || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED
        || wait.exit_record.status != 37 || wait.exit_record.process_identity != identity) finish(100);
#ifdef ZERO_PROCESS_INSPECT_COOKIE_BAD_EXPECTATION
    if (wait.exit_record.audit_cookie != (create.audit_cookie ^ UINT64_C(1))) finish(100);
#else
    if (wait.exit_record.audit_cookie != create.audit_cookie) finish(100);
#endif
    if (inspect(target) != 0 || inspection.process_identity != identity
        || inspection.audit_cookie != create.audit_cookie) finish(133);
#ifdef ZERO_PROCESS_INSPECT_BAD_EXPECTATION
    if (inspection.state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT) finish(134);
#else
    if (inspection.state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_EXITED) finish(134);
#endif
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE, target, 38)
#ifdef ZERO_PROCESS_INSPECT_OPERATION_BAD_EXPECTATION
        != -SYSCALL_EALREADY) finish(135);
#else
        != -SYSCALL_EOBJCLOSED) finish(135);
#endif
    if (inspect(target) != 0 || inspection.process_identity != identity
        || inspection.state != ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_EXITED
        || inspection.audit_cookie != create.audit_cookie) finish(136);
    if (invoke(SYSCALL_CAP_CLOSE, target, 0) != 0) finish(99);
    finish(0);
}
