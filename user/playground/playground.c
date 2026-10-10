/*
 * Playground root image.
 *
 * 这是 root image 槽的第二个 occupant：由 PLAYGROUND=1 选中，替换嵌进内核的
 * production init 镜像。它的存在理由是提供一个可迭代的实验平台（测 ABI、测新
 * 机制），而不是替代 production init 的证据角色——两者是不同的 artifact
 * personality，PASS 各自的固定记录也分开。
 *
 * 本文件只做最小的一步：验证固定启动描述，然后干净退出。它不消费 device、
 * registry、supervisor 或 spawn 任何现有 interface，因此内核里没有为新平台增加
 * 任何 seam。
 *
 * 约束（与 production init 相同，由 production_init.ld 在链接期强制）：
 * 无 .data、无 .bss、无 relocations。可写状态不允许存在。
 */

#include <zero/abi.h>
#include <zero/runtime.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/debug.h>

#define PLAYGROUND_AUDIT_COOKIE 0x504c415947524e44ULL /* "PLAYGRND" */

static __attribute__((noreturn)) void fail(uint64_t status) {
	char message[] = "zero: playground fail 00\n";
	static const char digits[] = "0123456789abcdef";
	message[22] = digits[(status >> 4) & 15];
	message[23] = digits[status & 15];
	(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)message,
		sizeof(message) - 1, 0, 0, 0, 0);
	process_exit(status);
}

static void report(const char *message, size_t length) {
	(void)zero_syscall6(SYSCALL_DEBUG_WRITE, (uintptr_t)message, length,
		0, 0, 0, 0);
}

/*
 * 固定启动描述校验。这里刻意重复 production init 的检查而不是共享一个
 * helper：两个 occupant 必须各自独立地对契约 fail closed，任何一方放宽都不能
 * 让另一方静默接受坏描述。
 */
static bool bootstrap_valid(
		const zero_experimental_construction_production_bootstrap_t *block,
		size_t size) {
	if(!block || ((uintptr_t)block & 7)
			|| size
				!= ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE)
		return false;
	if(block->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_MAGIC
			|| block->version != ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
			|| block->flags != 0
			|| block->size
				!= ZERO_EXPERIMENTAL_CONSTRUCTION_PRODUCTION_BOOTSTRAP_SIZE
			|| block->reserved0 != 0 || block->process_self == 0
			|| block->thread_self == 0 || block->root_resource_domain == 0
			|| block->reserved_authority0 != 0
			|| block->page_size != ZERO_PAGE_SIZE
			|| block->user_vaddr_min != ZERO_USER_VADDR_MIN
			|| block->user_vaddr_max != ZERO_USER_VADDR_MAX)
		return false;
	if((block->bundle_address == 0) != (block->bundle_bytes == 0)
			|| (block->bundle_address && ((block->bundle_address & (ZERO_PAGE_SIZE - 1))
				|| block->bundle_address < ZERO_USER_VADDR_MIN
				|| block->bundle_address >= ZERO_USER_VADDR_MAX
				|| block->bundle_bytes > ZERO_USER_VADDR_MAX - block->bundle_address)))
		return false;
	for(size_t i = 0; i < 4; i++) if(block->reserved1[i] != 0) return false;
	return true;
}

void playground_main(
		const zero_experimental_construction_production_bootstrap_t *block,
		size_t size) {
	static const char banner[] = "zero: playground up\n";
	report(banner, sizeof(banner) - 1);

	if(!bootstrap_valid(block, size)) fail(0x01);

	/*
	 * 不校验 audit cookie 的具体数值。当前固定启动描述里的 cookie 是内核侧写死的
	 * 常量（`src/kernel/production_init.c`），名字绑在 production init 上；只要
	 * 它还是编译期常量，第二个 occupant 就只能接受同一个值，校验它等于自称
	 * production init。这里只要求它非零，并把"cookie 应由 launch authorization
	 * 提供而非编译期常量"记为 DEV-007/KARCH-012 范围的 finding。
	 */
	if(block->audit_cookie == 0) fail(0x02);

	static const char ready[] = "zero: playground ready\n";
	report(ready, sizeof(ready) - 1);

	/* 干净退出即 acceptance completion；root 未干净退出会被内核 panic。 */
	process_exit(0);
}
