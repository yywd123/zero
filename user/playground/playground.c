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

#define PLAYGROUND_AUDIT_COOKIE 0x504c415947524e44ULL /* "PLAYGRND" */

/* 证据是 exit status，不是串口文本：内核不提供日志通道。 */
static __attribute__((noreturn)) void fail(uint64_t status) {
	process_exit(status);
}

/*
 * 固定启动描述校验。这里刻意重复 production init 的检查而不是共享一个
 * helper：两个 occupant 必须各自独立地对契约 fail closed，任何一方放宽都不能
 * 让另一方静默接受坏描述。
 */
void playground_main(
		const void *block, size_t size) {
	zero_experimental_construction_bootstrap_facts_t facts;
	if(zero_experimental_construction_bootstrap_open(block, size, &facts)
			!= 0 || facts.page_size != ZERO_PAGE_SIZE
			|| facts.user_vaddr_min != ZERO_USER_VADDR_MIN
			|| facts.user_vaddr_max != ZERO_USER_VADDR_MAX)
		fail(0x01);

	/*
	 * 不校验 audit cookie 的具体数值。当前固定启动描述里的 cookie 是内核侧写死的
	 * 常量（`src/kernel/production_init.c`），名字绑在 production init 上；只要
	 * 它还是编译期常量，第二个 occupant 就只能接受同一个值，校验它等于自称
	 * production init。这里只要求它非零，并把"cookie 应由 launch authorization
	 * 提供而非编译期常量"记为 DEV-007/KARCH-012 范围的 finding。
	 */
	if(facts.audit_cookie == 0) fail(0x02);

	/* 干净退出即 acceptance completion；root 未干净退出会被内核 panic。 */
	process_exit(0);
}
