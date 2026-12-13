/*
 * 官方可构建的模板 root 映像。
 *
 * 它不是产品：存在的唯一理由是证明 root 映像槽可被替换——在同样的固定启动描述、
 * 同样的 `production_init.ld` 约束（无 .data / 无 .bss / 无 relocation）下，另一个
 * occupant 也能启动并把结论写进 root 终止自述槽位，然后干净退出。
 *
 * 因此这里刻意只做三件事：校验启动描述够用、往自述槽位写一句话、`process_exit(0)`。
 * 它不消费 device、不建 endpoint、不 spawn 任何东西；想试新机制请另建 occupant，
 * 不要把实验堆进这个模板，否则它会重新变成 playground，而 gate 断言的那条性质
 * （"能启动 + 能自述"）就会被无关失败掩盖。
 *
 * 选择方式：`make ROOT_TEMPLATE=1`；默认 occupant 仍是 production init。
 */

#include <zero/abi.h>
#include <zero/runtime.h>
#include <zero/experimental/construction.h>

static __attribute__((noreturn)) void fail(uint64_t status) {
	process_exit(status);
}

/*
 * 往自述槽位写一行。语序固定为"先内容、最后 release 写 size"，Kernel 以 acquire 读；
 * 槽位不存在（attachment 缺失）时静默跳过，本模板不因此失败。
 */
static void report(uint64_t address, uint64_t capacity, const char *text,
		uint64_t length) {
	if(!address
			|| capacity < ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET + 1)
		return;
	uint8_t *base = (uint8_t *)(uintptr_t)address;
	uint64_t limit = capacity
		- ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET;
	if(length > limit) length = limit;
	for(uint64_t index = 0; index < length; ++index)
		base[ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET + index]
			= (uint8_t)text[index];
	__atomic_store_n(
		(uint64_t *)(base + ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_SIZE_OFFSET),
		length, __ATOMIC_RELEASE);
}

void root_template_main(const void *block, size_t size) {
	zero_experimental_construction_bootstrap_facts_t facts;
	if(zero_experimental_construction_bootstrap_open(block, size, &facts) != 0
			|| facts.page_size != ZERO_PAGE_SIZE
			|| facts.user_vaddr_min != ZERO_USER_VADDR_MIN
			|| facts.user_vaddr_max != ZERO_USER_VADDR_MAX)
		fail(1);

	/*
	 * 只要求非零，不比对具体值：当前 launch cookie 是内核侧写死的常量
	 * ROOT_IMAGE_AUDIT_COOKIE=0x5048494e49543031，名字绑在 production init 上，
	 * 任何第二个 occupant 都只能拿到同一个值。这正是 DEV-007 / KARCH-012 的缺口——
	 * cookie 应由启动描述提供，而不是编译期常量按某个 occupant 命名。
	 */
	if(facts.audit_cookie == 0) fail(2);

	uint64_t report_address = 0, report_capacity = 0;
	if(zero_experimental_construction_bootstrap_root_report(block, size,
			&report_address, &report_capacity) != 0)
		fail(3);

	/* 不带换行：dump 的分隔换行由 Kernel 作为 framing 补，内容里再带一个会多出空行。 */
	static const char line[] = "root-template: boot ok";
	report(report_address, report_capacity, line, sizeof(line) - 1);

	/* 干净退出即 completion；root 未干净退出会被内核当作 panic。 */
	process_exit(0);
}
