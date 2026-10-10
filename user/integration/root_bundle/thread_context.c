/* thread.thread_context 的外置 test init；上下文只由公共 THREAD_CREATE 设置。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall thread_context_main\nud2\n");
static unsigned char worker_stack[8192] __attribute__((aligned(4096)));
static uint64_t tls_word = UINT64_C(0xa5a55a5adeadbeef);
static long invoke(unsigned long n, unsigned long a) {
    asm volatile("int $0x80" : "+a"(n) : "D"(a) : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status);
    __builtin_trap();
}
/* 自定义线程入口没有C调用者；显式call提供SysV栈对齐，保留传入RDI/RSI。 */
asm(".text\n.global context_worker_entry\ncontext_worker_entry:\ncall context_worker\nud2\n");
extern void context_worker_entry(void);
void context_worker(unsigned long a, unsigned long b) {
    if (a != UINT64_C(0x1122334455667788)
        || b != UINT64_C(0x8877665544332211)) finish(91);
    uint64_t before, after;
    asm volatile("movq %%fs:0, %0" : "=r"(before) : : "memory");
#ifdef ZERO_THREAD_CONTEXT_BAD_EXPECTATION
    if (before != UINT64_C(0xa5a55a5adeadbeee)) finish(91);
#else
    if (before != UINT64_C(0xa5a55a5adeadbeef)) finish(91);
#endif
    invoke(SYSCALL_THREAD_YIELD, 0);
    asm volatile("movq %%fs:0, %0" : "=r"(after) : : "memory");
    if (after != UINT64_C(0xa5a55a5adeadbeef)) finish(91);
    finish(0);
}
void thread_context_main(const zero_experimental_construction_production_bootstrap_t *b,
                         unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || b->flags || b->reserved0 || b->reserved_authority0
        || !b->process_self) finish(96);
    zero_experimental_construction_thread_create_request_t request = {
        .size = sizeof(request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = b->process_self, .instruction_pointer = (unsigned long)context_worker_entry,
        .stack_base = (unsigned long)worker_stack, .stack_size = sizeof(worker_stack),
        .stack_pointer = (unsigned long)worker_stack + sizeof(worker_stack) - 16,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START,
        .initial_argument0 = UINT64_C(0x1122334455667788),
        .initial_argument1 = UINT64_C(0x8877665544332211), .fs_base = (unsigned long)&tls_word,
    };
    long worker = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&request);
    if (worker < 0) finish(97);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, worker) != 0) finish(98);
    for (;;) invoke(SYSCALL_THREAD_YIELD, 0);
}
