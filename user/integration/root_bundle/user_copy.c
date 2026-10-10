/* 用只读设备描述的独立输出buffer覆盖未映射copyout，不申请设备effect。 */
#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/device.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/execution.h>

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall user_copy_main\nud2\n");
static unsigned char reference[ZERO_EXPERIMENTAL_DEVICE_DISCOVERY_RECORD_SPAN_MAX];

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
void user_copy_main(const zero_experimental_construction_production_bootstrap_t *b,
                    unsigned long size) {
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH) finish(96);
    long catalog = invoke(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_OPEN, 0, 0, 0, 0, 0);
    if (catalog < 0) finish(268);
    long scan = invoke(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_SCAN, catalog, 0, 0, 0, 0);
    if (scan < 0) finish(268);
    zero_experimental_device_scan_next_descriptor_t next = {
        .size = sizeof(next), .epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
    };
    if (invoke(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_SCAN_NEXT, scan,
               (unsigned long)&next, 0, 0, 0) != ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM
        || !next.view_handle) finish(268);
    const unsigned long describe = ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_DESCRIBE;
    long bytes = invoke(describe, next.view_handle, 0, (unsigned long)reference,
                        sizeof(reference), 0);
    if (bytes < (long)sizeof(zero_experimental_device_record_header_t)
        || bytes > (long)sizeof(reference)) finish(268);
    /* 先由真实MAP/UNMAP建立未映射前提；恢复后每个输出字节都必须被改写。 */
    const unsigned long address = 0x3000000;
    volatile unsigned char *output = (volatile unsigned char *)address;
    long object = invoke(SYSCALL_MEMORY_CREATE, ZERO_PAGE_SIZE,
                         CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, 0, 0);
    if (object < 0 || invoke(SYSCALL_MEMORY_MAP, object, address,
                            MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(269);
    for (long i = 0; i < bytes; ++i) output[i] = reference[i] ^ 0xff;
    if (invoke(SYSCALL_MEMORY_UNMAP, object, 0, 0, 0, 0) != 0) finish(270);
    long result = invoke(describe, next.view_handle, 0, address, sizeof(reference), 0);
    unsigned char mismatch;
    asm volatile("cmp %[expected], %[observed]\n"
#ifdef ZERO_USER_COPY_BAD_EXPECTATION
                 "sete %[mismatch]"
#else
                 "setne %[mismatch]"
#endif
                 : [mismatch] "=qm"(mismatch)
                 : [observed] "r"(result), [expected] "r"((long)-SYSCALL_EFAULT)
                 : "cc");
    if (mismatch) finish(271);
    if (invoke(SYSCALL_MEMORY_MAP, object, address,
               MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0) != 0) finish(272);
    if (invoke(describe, next.view_handle, 0, address, sizeof(reference), 0) != bytes) finish(272);
    for (long i = 0; i < bytes; ++i)
        if (output[i] != reference[i]) finish(273);
    if (invoke(SYSCALL_MEMORY_UNMAP, object, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, object, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, next.view_handle, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, scan, 0, 0, 0, 0) != 0
        || invoke(SYSCALL_CAP_CLOSE, catalog, 0, 0, 0, 0) != 0) finish(274);
    finish(0);
}
