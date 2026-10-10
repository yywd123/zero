/* 普通RAM映射的protect/seal拒绝与重映射数据保持，不验收最终页回收。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall memory_object_main\nud2\n");
static long object;
static long invoke(unsigned long n, unsigned long a, unsigned long b,
                   unsigned long c, unsigned long d) {
    register unsigned long fourth asm("r10") = d;
    asm volatile("int $0x80" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(fourth)
                 : "rcx", "r11", "memory");
    return (long)n;
}
static __attribute__((noreturn)) void finish(unsigned long status) {
    invoke(SYSCALL_PROCESS_EXIT, status, 0, 0, 0);
    __builtin_trap();
}
void memory_object_main(const zero_experimental_construction_production_bootstrap_t *b,
                        unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH) finish(96);
    const unsigned long address = 0x3000000;
    volatile unsigned long *data = (volatile unsigned long *)address;
    object = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                    CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
                    | CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE, 0, 0);
    if (object < 0) finish(136);
    long invalid_map = -SYSCALL_EINVAL;
#ifdef ZERO_MEMORY_VALIDATION_BAD_EXPECTATION
    invalid_map = -SYSCALL_EPERM;
#endif
    if (invoke(SYSCALL_MEMORY_MAP, object, address, 0, 0) != invalid_map) finish(211);
    if (invoke(SYSCALL_MEMORY_MAP, object, address,
               MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != 0) finish(136);
    data[0] = UINT64_C(0x4d454d4f52595041);
    data[ZERO_PAGE_SIZE / sizeof(*data) - 1] = UINT64_C(0x5345414c454e4421);
    /* 未封装时合法的R→RW可恢复写入；仅WRITE不能表达x86用户页的保护。 */
    if (invoke(SYSCALL_MEMORY_PROTECT, object, MEMORY_PROT_WRITE, 0, 0) != -SYSCALL_EINVAL
        || invoke(SYSCALL_MEMORY_PROTECT, object, MEMORY_PROT_READ, 0, 0) != 0) finish(212);
    if (data[0] != UINT64_C(0x4d454d4f52595041)) finish(212);
    if (invoke(SYSCALL_MEMORY_PROTECT, object,
               MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(212);
    data[0] = UINT64_C(0x4d454d4f52595042);
    if (data[0] != UINT64_C(0x4d454d4f52595042)) finish(212);
    data[0] = UINT64_C(0x4d454d4f52595041);
    if (invoke(SYSCALL_MEMORY_PROTECT, object, MEMORY_PROT_READ, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_SEAL, object, 0, ZERO_PAGE_SIZE,
                  MEMORY_SEAL_NO_WRITE) != 0) finish(136);
    long expected = -SYSCALL_EPERM;
#ifdef ZERO_MEMORY_OBJECT_BAD_EXPECTATION
    expected = -SYSCALL_EINVAL;
#endif
    if (invoke(SYSCALL_MEMORY_PROTECT, object,
               MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != expected) finish(137);
    if (data[0] != UINT64_C(0x4d454d4f52595041)
        || data[ZERO_PAGE_SIZE / sizeof(*data) - 1] != UINT64_C(0x5345414c454e4421)) finish(138);
    if (invoke(SYSCALL_MEMORY_UNMAP, object, 0, 0, 0) != 0
        || invoke(SYSCALL_MEMORY_MAP, object, address,
                  MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0) != -SYSCALL_EPERM
        || invoke(SYSCALL_MEMORY_MAP, object, address, MEMORY_PROT_READ, 0) != 0) finish(139);
    if (data[0] != UINT64_C(0x4d454d4f52595041)
        || data[ZERO_PAGE_SIZE / sizeof(*data) - 1] != UINT64_C(0x5345414c454e4421)) finish(140);
    if (invoke(SYSCALL_MEMORY_UNMAP, object, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, object, 0, 0, 0) != 0) finish(141);
    finish(0);
}
