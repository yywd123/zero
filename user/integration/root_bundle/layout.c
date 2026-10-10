/* 外置 root 专用 integration member；只消费 public bootstrap 和退出 ABI。
 * 所有检查成功才退出；终态只报告事实，不由Kernel宣布业务PASS。
 */
#include <zero/experimental/construction.h>
#include <zero/abi.h>
#include <zero/experimental/execution.h>

#ifdef ZERO_ROOT_TAIL_LAUNCH
extern void tail_launch(unsigned long domain, const volatile unsigned char *bytes, unsigned long size);
#endif

asm(".section .text.entry,\"ax\"\n.global _start\n_start:\ncall layout_main\nud2\n");
static volatile unsigned char storage[5001];
static const volatile unsigned char payload[8193] = {[0 ... 8192] = 0x71};
#if defined(ZERO_ROOT_MAIN_BARE_EXIT) || defined(ZERO_ROOT_NONMAIN_PROCESS_EXIT)
static unsigned char other_stack[8192] __attribute__((aligned(4096)));
static __attribute__((noreturn)) void finish(unsigned long status);
static volatile unsigned long worker_go;
static void other_main(void) {
#ifdef ZERO_ROOT_NONMAIN_PROCESS_EXIT
    while (!worker_go) asm volatile("pause");
    finish(42);
#else
    for (;;) asm volatile("pause");
#endif
}
static long invoke(unsigned long n, unsigned long a) {
    register unsigned long number asm("rax") = n;
    asm volatile("int $0x80" : "+a"(number) : "D"(a) : "rcx", "r11", "memory");
    return (long)number;
}
#endif

static __attribute__((noreturn)) void finish(unsigned long status) {
    register unsigned long number asm("rax") = SYSCALL_PROCESS_EXIT;
    register unsigned long argument asm("rdi") = status;
    asm volatile("int $0x80" : "+a"(number) : "D"(argument) : "rcx", "r11", "memory");
    __builtin_trap();
}

void layout_main(const zero_experimental_construction_production_bootstrap_t *b,
                 unsigned long size) {
    /* 外部 fixture 固定的预期地址，不是 Kernel 布局事实；先比较再解引用。 */
    if ((unsigned long)b != 0x1a00000) finish(9);
    if (!b || size != sizeof(*b) || b->size != sizeof(*b)
        || b->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
        || b->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
        || b->flags || b->reserved0 || b->reserved_authority0
        || !b->process_self || !b->thread_self || !b->root_resource_domain
        || b->page_size != ZERO_PAGE_SIZE
        || b->user_vaddr_min != ZERO_USER_VADDR_MIN
        || b->user_vaddr_max != ZERO_USER_VADDR_MAX
        || b->bundle_address != 0x2000000 || b->bundle_bytes < 160
        || b->bundle_bytes > 512 * 1024) finish(1);
    for (unsigned i = 0; i < 4; ++i) if (b->reserved1[i]) finish(2);
    const volatile unsigned char *bundle = (const void *)b->bundle_address;
    /* fixture wire 属于外部 producer，不 include Kernel 私有索引头。 */
    const char magic[] = "ZEROBOOTINDEXEXP";
    for (unsigned i = 0; i < 16; ++i) if (bundle[i] != magic[i]) finish(3);
    unsigned long actual = 0;
    for (unsigned i = 0; i < 8; ++i) actual |= (unsigned long)bundle[24+i] << (i*8);
    if (actual != b->bundle_bytes) finish(4);
#ifdef ZERO_ROOT_TAIL_BYTES
    /* 外部producer紧排root段后追加opaque字节；只在这个init fixture内解释位置和内容。 */
    unsigned long segments = 0, index_bytes = 0;
    for (unsigned i = 0; i < 4; ++i) {
        index_bytes |= (unsigned long)bundle[16+i] << (i*8);
        segments |= (unsigned long)bundle[20+i] << (i*8);
    }
    if (!segments || segments > 8 || index_bytes != 80 + segments * 40
        || index_bytes > actual) finish(286);
    unsigned long tail_offset = index_bytes;
    for (unsigned long n = 0; n < segments; ++n) {
        unsigned long offset = 0, bytes = 0;
        for (unsigned i = 0; i < 8; ++i) {
            offset |= (unsigned long)bundle[80+n*40+i] << (i*8);
            bytes |= (unsigned long)bundle[88+n*40+i] << (i*8);
        }
        if (!bytes) continue;
        if (offset < index_bytes || offset > actual || bytes > actual - offset) finish(286);
        if (offset + bytes > tail_offset) tail_offset = offset + bytes;
    }
    if (tail_offset > actual || actual - tail_offset != ZERO_ROOT_TAIL_BYTES) finish(286);
    /* 逐字节读取证人，不是认证、authority或通用内容完整性承诺。 */
    unsigned long checksum = 0xcbf29ce484222325UL;
    for (unsigned long i = tail_offset; i < actual; ++i)
        checksum = (checksum ^ bundle[i]) * 0x100000001b3UL;
    if (checksum != ZERO_ROOT_TAIL_CHECKSUM) finish(287);
#endif
    unsigned long source_offset = 0;
    for (unsigned i = 0; i < 8; ++i) source_offset |= (unsigned long)bundle[80+i] << (i*8);
    extern const unsigned char _start[];
    unsigned long payload_offset = source_offset + (unsigned long)payload - (unsigned long)_start;
    if (payload_offset >= actual || sizeof(payload) > actual - payload_offset) finish(4);
    for (unsigned i = 0; i < sizeof(payload); ++i)
        if (bundle[payload_offset+i] != 0x71) finish(4);
    for (unsigned i = 0; i < sizeof(payload); ++i)
        if (payload[i] != 0x71) finish(5);
    /* 本 fixture 的独立 RW 段向上取整为两页；包含完整 BSS 与页尾。 */
    extern const volatile unsigned char _bss_start[], _bss_page_end[];
    unsigned long zero_bytes = (unsigned long)_bss_page_end - (unsigned long)_bss_start;
#if defined(ZERO_ROOT_MAIN_BARE_EXIT) || defined(ZERO_ROOT_NONMAIN_PROCESS_EXIT)
    if (zero_bytes < 16384 || zero_bytes > 24576) finish(6);
#else
    if (zero_bytes != 8192) finish(6);
#endif
    for (unsigned i = 0; i < zero_bytes; ++i) if (_bss_start[i]) finish(6);
    storage[0] = 0x42;
    if (storage[0] != 0x42) finish(7);
#ifdef ZERO_ROOT_TAIL_LAUNCH
    tail_launch(b->root_resource_domain, bundle + tail_offset, actual - tail_offset);
#endif
#ifdef ZERO_ROOT_LAYOUT_BAD_EXPECTATION
    /* 反向证人只改变 guest 断言；不改变 Kernel/terminal 或合法输入结构。 */
    if (payload[4096] != 0x72) finish(8);
#endif
#if defined(ZERO_ROOT_MAIN_BARE_EXIT) || defined(ZERO_ROOT_NONMAIN_PROCESS_EXIT)
    zero_experimental_construction_thread_create_request_t request = {
        .size = sizeof(request), .version = ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH,
        .process = b->process_self, .instruction_pointer = (unsigned long)other_main,
        .stack_base = (unsigned long)other_stack, .stack_size = sizeof(other_stack),
        .stack_pointer = (unsigned long)other_stack + sizeof(other_stack) - 16,
        .rights = ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START
            | ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT,
    };
    long other = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE, (unsigned long)&request);
    if (other < 0) finish(10);
    if (invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START, (unsigned long)other) != 0) finish(11);
    long state = invoke(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT, (unsigned long)other);
    if (state != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNABLE
        && state != ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNING) finish(12);
#ifdef ZERO_ROOT_NONMAIN_PROCESS_EXIT
    worker_go = 1;
    for (;;) invoke(SYSCALL_THREAD_YIELD, 0);
#else
    register unsigned long number asm("rax") = SYSCALL_THREAD_EXIT;
    asm volatile("int $0x80" : "+a"(number) : : "rcx", "r11", "memory");
    __builtin_trap();
#endif
#else
    finish(0);
#endif
}
