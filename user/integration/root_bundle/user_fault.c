/* 子进程触发x86异常或使返回帧失效；root只读取公开PROCESS_WAIT退出记录。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/wait.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall user_fault_main\nud2\n"
    ".section .text.fault,\"ax\"\n"
    ".global memory_payload, memory_instruction, memory_payload_end\n"
    "memory_payload:\nmovabs $0xffff800000000000, %rbx\n"
    "memory_instruction:\nmov (%rbx), %rax\nud2\nmemory_payload_end:\n"
    ".global ud_payload, ud_payload_end\nud_payload:\nud2\nud_payload_end:\n"
    ".global gp_payload, gp_payload_end\ngp_payload:\ncli\nud2\ngp_payload_end:\n"
    ".global sealed_payload, sealed_instruction, sealed_payload_end\n"
    "sealed_payload:\nmovabs $0x3100000, %rbx\n"
    "sealed_instruction:\nmovb $0x90, (%rbx)\nud2\nsealed_payload_end:\n"
    ".global nx_payload, nx_payload_end\n"
    "nx_payload:\nsub $16, %rsp\nmovb $0xc3, (%rsp)\ncall *%rsp\nud2\nnx_payload_end:\n");
extern unsigned char memory_payload[], memory_instruction[], memory_payload_end[];
extern unsigned char ud_payload[], ud_payload_end[], gp_payload[], gp_payload_end[];
extern unsigned char sealed_payload[], sealed_instruction[], sealed_payload_end[];
extern unsigned char nx_payload[], nx_payload_end[];
extern unsigned char self_unmap_return[], self_unmap_end[];
/* 使用THREAD_CREATE的initial_argument0接收目标namespace内的code handle。 */
static __attribute__((naked, used)) void self_unmap_payload(void) {
    asm volatile("mov %[number], %%eax\nint $0x80\n"
                 ".global self_unmap_return, self_unmap_end\n"
                 "self_unmap_return:\nud2\nself_unmap_end:\n"
                 : : [number] "i"((unsigned int)SYSCALL_MEMORY_UNMAP));
}
extern unsigned char self_protect_return[], self_protect_end[];
/* code保持RX，仅撤去当前用户栈的WRITE，单独覆盖RSP返回检查。 */
static __attribute__((naked, used)) void self_protect_payload(void) {
    asm volatile("mov %[number], %%eax\nmov %[read], %%esi\nint $0x80\n"
                 ".global self_protect_return, self_protect_end\n"
                 "self_protect_return:\nud2\nself_protect_end:\n"
                 : : [number] "i"((unsigned int)SYSCALL_MEMORY_PROTECT),
                     [read] "i"(MEMORY_PROT_READ));
}
/* vector是x86架构编号；instruction地址属于我们指定的child用户映射，不依赖Kernel布局。 */
static const struct {
    const unsigned char *begin, *end, *instruction;
    unsigned long vector, address, cookie;
} cases[] = {
    { memory_payload, memory_payload_end, memory_instruction, 14,
      UINT64_C(0xffff800000000000), UINT64_C(0x4641554c545046) },
    { ud_payload, ud_payload_end, ud_payload, 6, 0, UINT64_C(0x4641554c545544) },
    { gp_payload, gp_payload_end, gp_payload, 13, 0, UINT64_C(0x4641554c544750) },
    { sealed_payload, sealed_payload_end, sealed_instruction, 14,
      UINT64_C(0x3100000), UINT64_C(0x5345414c57524954) },
    /* instruction为空表示从栈取指，预期RIP与fault address均为call的目标。 */
    { nx_payload, nx_payload_end, NULL, 14,
      UINT64_C(0x3201fe0), UINT64_C(0x4e58535441434b) },
    { (const unsigned char *)self_unmap_payload, self_unmap_end, self_unmap_return,
      0, 0, UINT64_C(0x53454c46554e4d) },
    { (const unsigned char *)self_protect_payload, self_protect_end, self_protect_return,
      0, 0, UINT64_C(0x53454c4653544b) },
};
static zero_experimental_wait_process_exit_record_t previous;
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
void user_fault_main(const zero_experimental_construction_production_bootstrap_t *b,
                     unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || !b->root_resource_domain) finish(96);
    for (unsigned long i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const int self_unmap = cases[i].begin == (const unsigned char *)self_unmap_payload;
        const int self_protect = cases[i].begin == (const unsigned char *)self_protect_payload;
        const int self_return = self_unmap || self_protect;
        zero_experimental_construction_process_create_descriptor_t create = {
            .size = sizeof(create), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
            .resource_domain = b->root_resource_domain,
            .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
                | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY
                | ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT | CAP_RIGHT_CLOSE
                | (self_return ? ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY : 0),
            .abi_identity = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE,
            .audit_cookie = cases[i].cookie,
        };
        long process = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE,
                              (unsigned long)&create, 0, 0, 0, 0);
        long code = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                           CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE
                               | (self_unmap ? CAP_RIGHT_DUPLICATE : 0),
                           self_unmap ? CAP_ENTRY_DELEGATABLE : 0, 0, 0);
        /* 每个child使用新建的stack object；不把WAIT/EXITED当作复用同一栈的许可。 */
        long stack = invoke(SYSCALL_MEMORY_CREATE, 8192, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE
                                | (self_protect ? CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_DUPLICATE : 0),
                            self_protect ? CAP_ENTRY_DELEGATABLE : 0, 0, 0);
        if (process < 0 || code < 0 || stack < 0) finish(200);
        if (invoke(SYSCALL_MEMORY_MAP, code, 0x3000000,
                   MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(201);
        unsigned long bytes = (unsigned long)cases[i].end - (unsigned long)cases[i].begin;
        if (bytes == 0 || bytes > ZERO_PAGE_SIZE) finish(201);
        for (unsigned long j = 0; j < bytes; ++j)
            ((volatile unsigned char *)0x3000000)[j] = cases[i].begin[j];
        if (invoke(SYSCALL_MEMORY_PROTECT, code, MEMORY_PROT_READ, 0, 0, 0) != 0
            || invoke(SYSCALL_MEMORY_SEAL, code, 0, ZERO_PAGE_SIZE,
                      MEMORY_SEAL_NO_WRITE | MEMORY_SEAL_EXEC_FINAL, 0) != 0) finish(201);
        long protect_result = invoke(SYSCALL_MEMORY_PROTECT, code,
                                     MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0, 0);
        unsigned char protect_mismatch;
        asm volatile("cmp %[expected], %[result]\n"
#ifdef ZERO_USER_SEAL_PROTECT_BAD_EXPECTATION
                     "sete %[mismatch]"
#else
                     "setne %[mismatch]"
#endif
                     : [mismatch] "=q"(protect_mismatch)
                     : [result] "r"(protect_result), [expected] "i"(-SYSCALL_EPERM) : "cc");
        if (protect_mismatch) finish(239);
        if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                      code, process, 0x3100000, MEMORY_PROT_READ | MEMORY_PROT_EXEC, 0) != 0
            || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
                      stack, process, 0x3200000, MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0) finish(201);
        long child_memory = 0;
        if (self_unmap) {
            child_memory = invoke(SYSCALL_CAP_DERIVE, code, process, CAP_RIGHT_MEMORY_MAP, 0, 0);
            if (child_memory < 0) finish(246);
        } else if (self_protect) {
            child_memory = invoke(SYSCALL_CAP_DERIVE, stack, process, CAP_RIGHT_MEMORY_PROTECT, 0, 0);
            if (child_memory < 0) finish(250);
        }
        zero_experimental_construction_thread_create_request_t thread_request = {
            .size = sizeof(thread_request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
            .process = process, .instruction_pointer = 0x3100000,
            .stack_base = 0x3200000, .stack_size = 8192, .stack_pointer = 0x3201ff0,
            .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START | CAP_RIGHT_CLOSE,
            .initial_argument0 = (unsigned long)child_memory,
        };
        long thread = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
                             (unsigned long)&thread_request, 0, 0, 0, 0);
        if (thread < 0 || invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START,
                                thread, 0, 0, 0, 0) != 0) finish(202);
        long now = invoke(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0);
        if (now < 0) finish(202);
        zero_experimental_wait_process_wait_descriptor_t wait = {
            .size = sizeof(wait), .version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
            .deadline_ns = (unsigned long)now + UINT64_C(5000000000),
        };
        if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, process, (unsigned long)&wait, 0, 0, 0) != 0)
            finish(202);
        unsigned long vector = cases[i].vector;
#ifdef ZERO_USER_FAULT_BAD_EXPECTATION
        if (i == 0) vector = 15;
#endif
        if (cases[i].begin == sealed_payload) {
            unsigned char mismatch;
            asm volatile("cmp $14, %k1\n"
#ifdef ZERO_USER_SEALED_WRITE_BAD_EXPECTATION
                         "sete %0"
#else
                         "setne %0"
#endif
                         : "=q"(mismatch) : "r"(wait.exit_record.fault_vector) : "cc");
            if (mismatch) finish(235);
        }
        if (cases[i].begin == nx_payload) {
            unsigned char mismatch;
            asm volatile("cmp $14, %k1\n"
#ifdef ZERO_USER_NX_STACK_BAD_EXPECTATION
                         "sete %0"
#else
                         "setne %0"
#endif
                         : "=q"(mismatch) : "r"(wait.exit_record.fault_vector) : "cc");
            if (mismatch) finish(243);
        }
        if (self_unmap) {
            unsigned char mismatch;
            asm volatile("cmp $0, %k1\n"
#ifdef ZERO_USER_SELF_UNMAP_BAD_EXPECTATION
                         "sete %0"
#else
                         "setne %0"
#endif
                         : "=q"(mismatch) : "r"(wait.exit_record.fault_vector) : "cc");
            if (mismatch) finish(247);
        }
        if (self_protect) {
            unsigned char mismatch;
            asm volatile("cmp $0, %k1\n"
#ifdef ZERO_USER_SELF_PROTECT_STACK_BAD_EXPECTATION
                         "sete %0"
#else
                         "setne %0"
#endif
                         : "=q"(mismatch) : "r"(wait.exit_record.fault_vector) : "cc");
            if (mismatch) finish(251);
        }
        unsigned long instruction_address = cases[i].instruction
            ? 0x3100000 + (unsigned long)cases[i].instruction - (unsigned long)cases[i].begin
            : cases[i].address;
        if (wait.exit_record.fault_vector != vector) finish(203);
        if (wait.exit_record.record_size != sizeof(wait.exit_record)
            || wait.exit_record.record_version != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION
            || wait.exit_record.reason != ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT
            || wait.exit_record.status != (self_return ? -SYSCALL_EFAULT : -(long)cases[i].vector)
            || wait.exit_record.fault_address != cases[i].address
            || wait.exit_record.fault_instruction_pointer != instruction_address
            || wait.exit_record.audit_cookie != cases[i].cookie
            || wait.exit_record.process_identity == 0 || wait.exit_record.winning_thread_identity == 0
            || wait.exit_record.timestamp_ns == 0 || wait.exit_record.reserved != 0) finish(204);
        previous = wait.exit_record;
        if (invoke(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, process, (unsigned long)&wait, 0, 0, 0) != 0)
            finish(205);
        for (unsigned long j = 0; j < sizeof(previous); ++j)
            if (((const unsigned char *)&previous)[j] != ((const unsigned char *)&wait.exit_record)[j]) finish(205);
        if (invoke(SYSCALL_CAP_CLOSE, thread, 0, 0, 0, 0) != 0
            || invoke(SYSCALL_CAP_CLOSE, process, 0, 0, 0, 0) != 0
            || invoke(SYSCALL_MEMORY_UNMAP, code, 0, 0, 0, 0) != 0
            || invoke(SYSCALL_CAP_CLOSE, code, 0, 0, 0, 0) != 0
            || invoke(SYSCALL_CAP_CLOSE, stack, 0, 0, 0, 0) != 0) finish(206);
    }
    finish(0);
}
