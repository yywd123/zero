/* 在8个cap-entry额度的同一domain中实际运行client，验证满额MOVE不要求额外额度。
 * Client检查额度恢复，target实际消费MOVE handle；WAIT接收结果，不以退出或close证明最终回收。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/wait.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall cap_quota_move_main\nud2\n");
extern unsigned char cap_quota_payload_end[];
extern unsigned char cap_quota_target_end[];
#define QUOTA_CONTENT UINT64_C(0x716d6f7665636170)
#ifdef ZERO_CAP_QUOTA_TARGET_BAD_EXPECTATION
#define TARGET_CONTENT_REJECT "je 1f\n"
#else
#define TARGET_CONTENT_REJECT "jne 1f\n"
#endif
#ifdef ZERO_CAP_QUOTA_MOVE_BAD_EXPECTATION
#define MOVE_ACCEPT "js 3f\n"
#else
#define MOVE_ACCEPT "jns 3f\n"
#endif
#ifdef ZERO_CAP_QUOTA_CLOSE_BAD_EXPECTATION
#define RESTORED_ACCEPT "js 10f\n"
#else
#define RESTORED_ACCEPT "jns 10f\n"
#endif
/* payload无外部调用、数据引用或绝对代码地址；复制到child的RX映射后仍自洽。
 * RDI指向control页：两项client命名空间handle，以及MOVE返回值/发布标志；不使用父进程handle数值。 */
__attribute__((naked, noinline)) void cap_quota_payload(void) {
    asm volatile(
        "mov %%rdi, %%r12\nmov (%%r12), %%r13\nmov 8(%%r12), %%r14\nxor %%ebx, %%ebx\n"
        "1:\nmov $%c[duplicate], %%eax\nmov %%r13, %%rdi\n"
        "mov $%c[filler_rights], %%esi\nxor %%edx, %%edx\nint $0x80\n"
        "test %%rax, %%rax\njs 2f\ntest %%ebx, %%ebx\njnz 7f\nmov %%rax, %%r15\n"
        "7:\npush %%rax\ninc %%ebx\ncmp $8, %%ebx\njb 1b\njmp 6f\n"
        "2:\ncmp $%c[quota_error], %%rax\njne 6f\ncmp $6, %%ebx\njne 6f\n"
        "mov $%c[move], %%eax\nmov %%r13, %%rdi\nmov %%r14, %%rsi\n"
        "mov $%c[reduced], %%edx\nxor %%r10d, %%r10d\nmov $%c[memory_type], %%r8d\nint $0x80\n"
        "test %%rax, %%rax\n" MOVE_ACCEPT "mov $167, %%edi\njmp 9f\n"
        "3:\nmov %%rax, 16(%%r12)\nmov $%c[close], %%eax\nmov %%r13, %%rdi\nint $0x80\n"
        "cmp $%c[stale_error], %%rax\nje 4f\nmov $168, %%edi\njmp 9f\n"
        /* MOVE之后额度仍满：从仍有效的filler duplicate，排除其它资源种类的额度。 */
        "4:\nmov $%c[duplicate], %%eax\nmov %%r15, %%rdi\n"
        "mov $%c[filler_rights], %%esi\nxor %%edx, %%edx\nint $0x80\n"
        "cmp $%c[quota_error], %%rax\nje 5f\nmov $169, %%edi\njmp 9f\n"
        /* 每个filler handle只压栈一次，至多8项；成功路径明确为6项。 */
        "5:\npop %%rdi\nmov $%c[close], %%eax\nint $0x80\n"
        "test %%rax, %%rax\njnz 11f\ndec %%ebx\njnz 5b\n"
        /* 重填六项再确认满额，只验证cap-entry额度，不推断object或页回收。 */
        "8:\nmov $%c[duplicate], %%eax\nmov %%r14, %%rdi\n"
        "mov $%c[process_rights], %%esi\nxor %%edx, %%edx\nint $0x80\n"
        "test %%rax, %%rax\n" RESTORED_ACCEPT "mov $181, %%edi\njmp 9f\n"
        "10:\npush %%rax\ninc %%ebx\ncmp $6, %%ebx\njb 8b\n"
        "mov $%c[duplicate], %%eax\nmov %%r14, %%rdi\n"
        "mov $%c[process_rights], %%esi\nxor %%edx, %%edx\nint $0x80\n"
        "cmp $%c[quota_error], %%rax\nje 12f\nmov $182, %%edi\njmp 9f\n"
        "12:\npop %%rdi\nmov $%c[close], %%eax\nint $0x80\n"
        "test %%rax, %%rax\njnz 11f\ndec %%ebx\njnz 12b\n"
        /* 对齐x86 store发布此前写入的handle；Root用acquire读取，未把WAIT当C数据同步。 */
        "movq $1, 24(%%r12)\nxor %%edi, %%edi\njmp 9f\n"
        "11:\nmov $180, %%edi\njmp 9f\n6:\nmov $164, %%edi\n"
        "9:\nmov $%c[exit], %%eax\nint $0x80\nud2\n"
        ".global cap_quota_payload_end\ncap_quota_payload_end:\n"
        : : [duplicate] "i" (SYSCALL_CAP_DUPLICATE), [move] "i" (SYSCALL_CAP_MOVE),
            [close] "i" (SYSCALL_CAP_CLOSE), [exit] "i" (SYSCALL_PROCESS_EXIT),
            [reduced] "i" (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE),
            [filler_rights] "i" (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE),
            [process_rights] "i" (ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY | CAP_RIGHT_CLOSE),
            [memory_type] "i" (ZERO_ABI_OBJECT_MEMORY_OBJECT),
            [quota_error] "i" (-SYSCALL_EDQUOT), [stale_error] "i" (-SYSCALL_ESTALE)
        : "memory");
}
/* Target只接收自己的handle；内容检查发生在独立地址空间的真实MAP之后。 */
__attribute__((naked, noinline)) void cap_quota_target_payload(void) {
    asm volatile(
        "mov %%rdi, %%r12\nmov $%c[map], %%eax\nmov $0x3600000, %%esi\n"
        "mov $%c[read], %%edx\nint $0x80\ntest %%rax, %%rax\njnz 2f\n"
        "movabs %[content], %%r13\ncmp %%r13, (%%rsi)\n" TARGET_CONTENT_REJECT
        "mov $%c[unmap], %%eax\nmov %%r12, %%rdi\nint $0x80\ntest %%rax, %%rax\njnz 2f\n"
        "mov $%c[close], %%eax\nmov %%r12, %%rdi\nint $0x80\ntest %%rax, %%rax\njnz 2f\n"
        "xor %%edi, %%edi\njmp 3f\n1:\nmov $225, %%edi\njmp 3f\n"
        "2:\nmov $226, %%edi\n3:\nmov $%c[exit], %%eax\nint $0x80\nud2\n"
        ".global cap_quota_target_end\ncap_quota_target_end:\n"
        : : [map] "i" (SYSCALL_MEMORY_MAP), [unmap] "i" (SYSCALL_MEMORY_UNMAP),
            [close] "i" (SYSCALL_CAP_CLOSE), [exit] "i" (SYSCALL_PROCESS_EXIT),
            [read] "i" (MEMORY_PROT_READ), [content] "i" (QUOTA_CONTENT)
        : "memory");
}
static long objects[4];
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
void cap_quota_move_main(const zero_experimental_construction_production_bootstrap_t *b,
                         unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    zero_experimental_construction_resource_domain_create_descriptor_t quota = {
        .size = sizeof(quota), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .parent_domain = b->root_resource_domain,
        .child_domain_quota = 1, .process_quota = 2, .thread_quota = 2, .cap_entry_quota = 8,
        .committed_page_quota = 32, .endpoint_fixed_byte_quota = 1, .queued_message_byte_quota = 1,
        .waiter_quota = 1, .deadline_quota = 1, .futex_registration_quota = 1,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS | CAP_RIGHT_CLOSE,
        .audit_cookie = UINT64_C(0x51554f5441444f4d),
    };
    long domain = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_RESOURCE_DOMAIN_CREATE,
                         (unsigned long)&quota, 0, 0, 0, 0);
    if (domain < 0) finish(170);
    zero_experimental_construction_process_create_descriptor_t create = {
        .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .resource_domain = domain,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
            | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
            | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE,
        .capability_flags = CAP_ENTRY_DELEGATABLE,
        .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
        .audit_cookie = UINT64_C(0x51554f5441544754),
    };
    long target = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE,
                         (unsigned long)&create, 0, 0, 0, 0);
    create.capability_flags = 0;
    create.audit_cookie = UINT64_C(0x51554f5441434c49);
    long client = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE,
                         (unsigned long)&create, 0, 0, 0, 0);
    if (target < 0 || client < 0) finish(171);
    for (unsigned long i = 0; i < 4; ++i) {
        unsigned long rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE;
        if (i == 0) rights |= CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL;
        objects[i] = invoke(SYSCALL_MEMORY_CREATE, i == 1 || i == 3 ? 8192 : ZERO_PAGE_SIZE, rights, 0, 0, 0);
        if (objects[i] < 0) finish(172);
    }
    if (invoke(SYSCALL_MEMORY_MAP, objects[0], 0x3000000,
               MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(172);
    unsigned long bytes = (unsigned long)cap_quota_payload_end - (unsigned long)cap_quota_payload;
    unsigned long target_bytes = (unsigned long)cap_quota_target_end - (unsigned long)cap_quota_target_payload;
    if (bytes == 0 || bytes > 2048 || target_bytes == 0 || target_bytes > 2048) finish(172);
    for (unsigned long i = 0; i < bytes; ++i)
        ((volatile unsigned char *)0x3000000)[i] = ((const unsigned char *)cap_quota_payload)[i];
    for (unsigned long i = 0; i < target_bytes; ++i)
        ((volatile unsigned char *)0x3000800)[i] = ((const unsigned char *)cap_quota_target_payload)[i];
    if (invoke(SYSCALL_MEMORY_PROTECT, objects[0], MEMORY_PROT_READ, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_SEAL, objects[0], 0, ZERO_PAGE_SIZE,
                  MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  objects[0], client, 0x3100000, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  objects[1], client, 0x3200000, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  objects[0], target, 0x3400000, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  objects[3], target, 0x3500000, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0
        || invoke(SYSCALL_MEMORY_MAP, objects[2], 0x3300000,
                  MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0
        || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                  objects[2], client, 0x3300000, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0) finish(173);
    const unsigned long source_rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
        | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE;
    long source = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE, source_rights,
                         CAP_ENTRY_DELEGATABLE | CAP_ENTRY_TRANSFERABLE, 0, 0);
    if (source < 0) finish(174);
    if (invoke(SYSCALL_MEMORY_MAP, source, 0x3700000, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0)
        finish(174);
    *(volatile unsigned long *)0x3700000 = QUOTA_CONTENT;
    if (invoke(SYSCALL_MEMORY_UNMAP, source, 0, 0, 0, 0) != 0) finish(174);
    long child_source = invoke(SYSCALL_CAP_DERIVE, source, client, source_rights,
                               CAP_ENTRY_TRANSFERABLE, ZERO_ABI_OBJECT_MEMORY_OBJECT);
    long child_target = invoke(SYSCALL_CAP_DERIVE, target, client,
                               ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
                                   | CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE,
                               0, ZERO_ABI_OBJECT_PROCESS);
    if (child_source < 0 || child_target < 0) finish(174);
    ((volatile unsigned long *)0x3300000)[0] = child_source;
    ((volatile unsigned long *)0x3300000)[1] = child_target;
    ((volatile unsigned long *)0x3300000)[2] = 0;
    __atomic_store_n((unsigned long *)0x3300018, 0, __ATOMIC_RELAXED);
    zero_experimental_construction_thread_create_request_t thread_request = {
        .size = sizeof(thread_request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = client, .instruction_pointer = 0x3100000,
        .stack_base = 0x3200000, .stack_size = 8192, .stack_pointer = 0x3201ff0,
        .initial_argument0 = 0x3300000,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START | CAP_RIGHT_CLOSE,
    };
    long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
                         (unsigned long)&thread_request, 0, 0, 0, 0);
    if (thread < 0 || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, thread, 0, 0, 0, 0) != 0)
        finish(175);
    long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0);
    if (now < 0) finish(176);
    zero_experimental_wait_process_wait_descriptor_t wait = {
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .deadline_ns = (unsigned long)now + UINT64_C(5000000000),
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, client, (unsigned long)&wait, 0, 0, 0) != 0
        || wait.exit_record.record_size != sizeof(wait.exit_record)
        || wait.exit_record.record_version != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
        || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
        || wait.exit_record.audit_cookie != create.audit_cookie) finish(176);
    if (wait.exit_record.status != 0) finish((unsigned long)wait.exit_record.status);
    if (__atomic_load_n((unsigned long *)0x3300018, __ATOMIC_ACQUIRE) != 1) finish(227);
    unsigned long moved = ((volatile unsigned long *)0x3300000)[2];
    thread_request.process = target;
    thread_request.instruction_pointer = 0x3400800;
    thread_request.stack_base = 0x3500000;
    thread_request.stack_pointer = 0x3501ff0;
    thread_request.initial_argument0 = moved;
    long target_thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
                                (unsigned long)&thread_request, 0, 0, 0, 0);
    if (target_thread < 0 || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START,
                                   target_thread, 0, 0, 0, 0) != 0) finish(227);
    now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0);
    if (now < 0) finish(227);
    wait = (zero_experimental_wait_process_wait_descriptor_t){
        .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
        .deadline_ns = (unsigned long)now + UINT64_C(5000000000),
    };
    if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, target, (unsigned long)&wait, 0, 0, 0) != 0
        || wait.exit_record.record_size != sizeof(wait.exit_record)
        || wait.exit_record.record_version != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
        || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
        || wait.exit_record.audit_cookie != UINT64_C(0x51554f5441544754)) finish(227);
    if (wait.exit_record.status != 0) finish((unsigned long)wait.exit_record.status);
    if (invoke(SYSCALL_CAP_CLOSE, thread, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, target_thread, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, client, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, target, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, source, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, objects[0], 0, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_UNMAP, objects[2], 0, 0, 0, 0) != 0) finish(177);
    for (unsigned long i = 0; i < 4; ++i)
        if (invoke(SYSCALL_CAP_CLOSE, objects[i], 0, 0, 0, 0) != 0) finish(177);
    if (invoke(SYSCALL_CAP_CLOSE, domain, 0, 0, 0, 0) != 0) finish(177);
    finish(0);
}
