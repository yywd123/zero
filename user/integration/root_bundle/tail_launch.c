/* 外置fixture从bundle尾部启动原runtime payload；只消费public ABI，不判断私有回收。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/wait.h>

#define CODE_ADDRESS UINT64_C(0x400000)
#define STACK_ADDRESS UINT64_C(0x4800000)
#define BOOTSTRAP_ADDRESS UINT64_C(0x4900000)
#define STAGING_ADDRESS UINT64_C(0x4a00000)
#define CHILD_COOKIE UINT64_C(0x5441494c53504157)
static long child;
#ifdef ZERO_TAIL_SUPERVISOR
static long supervisor_domain, payload_domain, payload_object;
#endif
static long invoke(unsigned long n, unsigned long a, unsigned long b,
                   unsigned long c, unsigned long d, unsigned long e) {
    register unsigned long fourth asm("r10") = d;
    register unsigned long fifth asm("r8") = e;
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(fourth), "r"(fifth)
                 : "rcx", "r11", "memory");
    return (long)n;
}
static long wait_child(zero_experimental_wait_process_wait_descriptor_t *wait) {
    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0);
    if (now < 0) return now;
    *wait = (zero_experimental_wait_process_wait_descriptor_t) {
        .size = sizeof(*wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .deadline_ns = (unsigned long)now + UINT64_C(3000000000),
    };
    return invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, child, (unsigned long)wait, 0, 0, 0);
}
static __attribute__((noreturn)) void fail(unsigned long status) {
    /* 有child时先终止并有限等待；清理失败不替换原断言。root终态不声称全机回收。 */
    if (child > 0) {
        invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE, child, status, 0, 0, 0);
        zero_experimental_wait_process_wait_descriptor_t wait;
        wait_child(&wait);
    }
    invoke(SYSCALL_PROCESS_EXIT, status, 0, 0, 0, 0);
    __builtin_trap();
}
#ifdef ZERO_TAIL_SUPERVISOR
static long create_domain(unsigned long parent, int supervisor) {
    unsigned long quota = supervisor ? 2 * 1024 * 1024 : 1024 * 1024;
    zero_experimental_construction_resource_domain_create_descriptor_t descriptor = {
        .size = sizeof(descriptor), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .parent_domain = parent, .child_domain_quota = supervisor ? 65 : 64,
        .process_quota = supervisor ? 65 : 64, .thread_quota = supervisor ? 65 : 64,
        /* 原fixture的supervisor额度256与payload额度32；不是Kernel实现常量。 */
        .cap_entry_quota = supervisor ? 288 : 32, .committed_page_quota = quota,
        .endpoint_fixed_byte_quota = quota, .queued_message_byte_quota = quota,
        .waiter_quota = quota, .deadline_quota = quota, .futex_registration_quota = quota,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_CHILD
            | ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS
            | CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE,
        .capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
        .audit_cookie = supervisor ? UINT64_C(0x5355504552564953) : UINT64_C(0x534d4f4b45444f4d),
    };
    return invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_RESOURCE_DOMAIN_CREATE,
                  (unsigned long)&descriptor, 0, 0, 0, 0);
}
#endif
void tail_launch(unsigned long domain, const volatile unsigned char *bytes, unsigned long size) {
    unsigned long code_size = size, stack_size = 8192;
    const volatile unsigned char *code_bytes = bytes;
#ifdef ZERO_TAIL_SUPERVISOR
    if (size < 16) fail(288);
    unsigned long supervisor_size = 0, payload_size = 0;
    for (unsigned i = 0; i < 8; ++i) {
        supervisor_size |= (unsigned long)bytes[i] << (8 * i);
        payload_size |= (unsigned long)bytes[8 + i] << (8 * i);
    }
    if (!supervisor_size || supervisor_size > 128 * 1024 || !payload_size
        || payload_size > 64 * 1024 || size != 16 + supervisor_size + payload_size) fail(288);
    code_size = supervisor_size;
    code_bytes = bytes + 16;
    stack_size = 4 * ZERO_PAGE_SIZE;
    supervisor_domain = create_domain(domain, 1);
    if (supervisor_domain < 0) fail(295);
    payload_domain = create_domain(supervisor_domain, 0);
    if (payload_domain < 0) fail(295);
    domain = supervisor_domain;
#else
    if (!size || size > ZERO_PAGE_SIZE) fail(288);
#endif
    unsigned long code_extent = (code_size + ZERO_PAGE_SIZE - 1) & ~(ZERO_PAGE_SIZE - 1);
    zero_experimental_construction_process_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE | CAP_RIGHT_CLOSE,
        .audit_cookie = CHILD_COOKIE,
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
    };
    child = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE, (unsigned long)&create, 0, 0, 0, 0);
    if (child < 0) fail(288);
    long source_domain = domain;
    unsigned long domain_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS | CAP_RIGHT_CLOSE;
    unsigned long domain_flags = 0;
#ifdef ZERO_TAIL_SUPERVISOR
    source_domain = payload_domain;
    domain_rights |= CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE;
    domain_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE;
    /* 先装一份不同用途的domain，避免固定slot 1恰好掩盖bootstrap未消费。 */
    long unused_domain = invoke(SYSCALL_CAP_DERIVE, domain, child,
        ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS | CAP_RIGHT_CLOSE,
        0, ZERO_ABI_OBJECT_RESOURCE_DOMAIN);
    if (unused_domain < 0) fail(289);
#endif
    long target_domain = invoke(SYSCALL_CAP_DERIVE, source_domain, child,
        domain_rights, domain_flags, ZERO_ABI_OBJECT_RESOURCE_DOMAIN);
    if (target_domain < 0) fail(289);
    long code = invoke(SYSCALL_MEMORY_CREATE, code_extent,
        CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0, 0, 0);
    long stack = invoke(SYSCALL_MEMORY_CREATE, stack_size, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0);
    long bootstrap = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
        CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0, 0, 0);
    if (code < 0 || stack < 0 || bootstrap < 0
        || invoke(SYSCALL_MEMORY_MAP, code, STAGING_ADDRESS, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) fail(290);
    for (unsigned long i = 0; i < code_size; ++i) ((volatile unsigned char *)STAGING_ADDRESS)[i] = code_bytes[i];
    if (invoke(SYSCALL_MEMORY_PROTECT, code, MEMORY_PROT_READ, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_SEAL, code, 0, code_extent, MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS, code, child,
                  CODE_ADDRESS, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, code, 0, 0, 0, 0) != 0) fail(290);
#ifdef ZERO_TAIL_SUPERVISOR
    unsigned long payload_extent = (payload_size + ZERO_PAGE_SIZE - 1) & ~(ZERO_PAGE_SIZE - 1);
    payload_object = invoke(SYSCALL_MEMORY_CREATE, payload_extent,
        CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0, 0, 0);
    if (payload_object < 0 || invoke(SYSCALL_MEMORY_MAP, payload_object, STAGING_ADDRESS,
        MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) fail(290);
    for (unsigned long i = 0; i < payload_size; ++i)
        ((volatile unsigned char *)STAGING_ADDRESS)[i] = bytes[16 + supervisor_size + i];
    if (invoke(SYSCALL_MEMORY_PROTECT, payload_object, MEMORY_PROT_READ, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_SEAL, payload_object, 0, payload_extent, MEMORY_SEAL_NO_WRITE, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS, payload_object,
                  child, 0x600000, MEMORY_PROT_READ, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, payload_object, 0, 0, 0, 0) != 0) fail(290);
#endif
    if (invoke(SYSCALL_MEMORY_MAP, bootstrap, STAGING_ADDRESS, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) fail(290);
    /* offset 8是本fixture的bootstrap字段，写入实际target namespace handle。 */
    ((volatile unsigned long *)STAGING_ADDRESS)[1] = target_domain;
#ifdef ZERO_TAIL_SUPERVISOR
    ((volatile unsigned long *)STAGING_ADDRESS)[0] = 0x600000;
    ((volatile unsigned long *)STAGING_ADDRESS)[1] = payload_size;
    ((volatile unsigned long *)STAGING_ADDRESS)[2] = target_domain;
#ifdef ZERO_TAIL_SUPERVISOR_DOMAIN_BAD
    ((volatile unsigned long *)STAGING_ADDRESS)[2] = 0;
#endif
#endif
    if (invoke(SYSCALL_MEMORY_PROTECT, bootstrap, MEMORY_PROT_READ, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_SEAL, bootstrap, 0, ZERO_PAGE_SIZE, MEMORY_SEAL_NO_WRITE, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS, bootstrap, child,
                  BOOTSTRAP_ADDRESS, MEMORY_PROT_READ, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, bootstrap, 0, 0, 0, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS, stack, child,
                  STACK_ADDRESS, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0) fail(290);
    zero_experimental_construction_thread_create_request_t request = {
        .size = sizeof(request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = child, .instruction_pointer = CODE_ADDRESS,
        .stack_base = STACK_ADDRESS, .stack_size = stack_size, .stack_pointer = STACK_ADDRESS + stack_size - 16,
        .initial_argument0 = BOOTSTRAP_ADDRESS, .initial_argument1 = 16,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START | CAP_RIGHT_CLOSE,
    };
#ifdef ZERO_TAIL_SUPERVISOR
    request.initial_argument1 = 24;
#endif
    long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&request, 0, 0, 0, 0);
    if (thread < 0 || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, thread, 0, 0, 0, 0) != 0) fail(291);
    zero_experimental_wait_process_wait_descriptor_t wait;
    if (wait_child(&wait) != 0 || wait.exit_record.record_size != sizeof(wait.exit_record)
        || wait.exit_record.record_version != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
        || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
        || !wait.exit_record.process_identity || !wait.exit_record.winning_thread_identity
        || wait.exit_record.audit_cookie != CHILD_COOKIE) fail(292);
    long expected = 0;
#ifdef ZERO_TAIL_CHILD_STATUS_BAD_EXPECTATION
    expected = 1;
#endif
    if (wait.exit_record.status != expected) fail(293);
    /* WAIT只是公开终态，不是join或最终回收；close不提升这个保证。 */
    long handles[] = {thread, code, stack, bootstrap, child};
    for (unsigned i = 0; i < sizeof(handles) / sizeof(handles[0]); ++i)
        if (invoke(SYSCALL_CAP_CLOSE, handles[i], 0, 0, 0, 0) != 0) fail(294);
    child = 0;
#ifdef ZERO_TAIL_SUPERVISOR
    long external_handles[] = {payload_object, payload_domain, supervisor_domain};
    for (unsigned i = 0; i < sizeof(external_handles) / sizeof(external_handles[0]); ++i)
        if (invoke(SYSCALL_CAP_CLOSE, external_handles[i], 0, 0, 0, 0) != 0) fail(294);
#endif
}
