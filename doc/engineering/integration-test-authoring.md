# 集成测试编写规范

状态：`编写合同已确认；核心布局已实现；runtime profile/payload supervisor链路已完成，backend-neutral seam待完成`

本文规定新增 integration 测试的文件边界、注册方式、执行环境、fixture、故障注入和资源闭合要求。
当前module translation unit、suite/profile catalog、x86-64 architecture integration目录和QEMU completion
backend已经落地。普通suite仍有少量x86-64 observation/transport直接依赖，focused profile由runtime manifest选择，
通用capability skip reason和非QEMU backend尚未实现。测试语义和证据边界仍以
`../roadmap/testing.md`为准。

## 适用范围

当前外置迁移首片为 `process.process_wait`：`user/integration/root_bundle/process_wait.c`
只消费 public construction/wait/clock/execution ABI，原 NASM 的 EAGAIN、deadline
ETIMEDOUT、pre-cancel ECANCELED、terminate73、reason/status、重复identity断言迁入 C。
`root-process-wait` 与 `root-process-wait-bad` 在同一 EFI 上换 bundle；坏例只把 status
期望73改74并以 PROCESS_EXIT(107)失败。host 检查 typed main status，不读 private panic。
旧公共消费者分支已退役；inert/dead inspect、wait-operation 与其他内部事务仍有独立价值而保留。
该受限切片不证明现有 kernel integration dispatcher 已整体退出 Kernel closure。

使用本模板的测试必须执行 production kernel transaction、真实 syscall/entry 路径或真实跨 CPU
publication/teardown 路径。纯 parser、overflow、状态 helper 和不需要 guest/target 环境的 transaction
测试优先留在 host unit 层。

每个catalog suite恰好由一个integration C文件导出：

```text
src/integration/tests/<module>.c
```

这里的“模块”通常是production responsibility或明确的cross-cutting mechanism，例如`endpoint`、`waitset`、
`memory`或`wait_operation`，不是Phase、QEMU设备或临时bug名。一个production subsystem可以由少量明确命名
的mechanism suites覆盖；已被取代且没有当前acceptance价值的lane应物理退役，历史证据留在checkpoint。禁止的是
复制同一suite/case registry，或按单个case建立大量C文件。

需要执行目标架构 ring 3 代码时，每个 NASM image 放在：

```text
src/arch/<arch>/bin/integration/<module>/<image>.nasm
```

不需要目标代码的 kernel-only integration case 不创建空 NASM。共享 production userspace runtime 的场景
应链接同一 runtime/service 组件；不得用 NASM 重新实现 service transaction。

推荐布局：

```text
src/integration/
    environment.c
    catalog.c                           # 组合suite/profile、稳定顺序和aggregate oracle
    tests/
        endpoint.c                       # endpoint 的唯一 integration C 文件
    user/
        registry_broker.c                # 复用production service组件的userspace guest
        smoke_supervisor.c               # 启动外置runtime payload的userspace manager
        smoke_supervisor_plan.c          # fixed flat-image/exit-status helper
src/arch/x86_64/bin/integration/
    endpoint/
        ring3_endpoint_wait.nasm
    registry/
        ring3_registry_broker.nasm       # userspace guest entry/child payload
src/integration/tests/
    common_arch.c                         # arch boot/loader/observation adapter
src/arch/x86_64/integration/
    entry.c                              # architecture integration entry
    runner.c                             # deterministic runner
    guest_loader.c                       # flat guest image loader
    syscall_transport.c                  # x86-64 test syscall adapter
    qemu_backend.c                       # QEMU completion backend
include/integration/
    framework.h                          # case、suite、profile、backend和environment模型
    catalog.h                            # profile选择接口
    platform.h                           # architecture-neutral target platform contract
    hooks.h                              # integration内部hook实现接口
```

现有active suites已达到该目录布局。修改已有suite时必须继续在其owner文件中维护case和私有fixture，不能
复制第二份测试表或把模块逻辑重新放回架构入口。`check-integration-layout`只保护architecture目录边界；
suite ownership仍需source review和catalog检查共同保证。

`user/integration/`中的文件属于userspace executable composition，不得进入kernel `C_SRCS`；它们通过
独立USER build规则链接`user/runtime/`和`user/service/`组件。kernel integration、arch
integration和userspace guest必须由正向source groups分别拥有，禁止先递归收进production再按路径排除。

KARCH-012要求target userspace test dispatcher、fixture和被测外部component由指定bundle的root通过普通public Kernel ABI运行，
不要求固定首验证器、认证链或专用verified launch。它们的内容、profile和member identity不得成为Kernel source/include/generated/config/link输入；
当前embedded integration supervisor和runtime manifest/payload链路在实现迁移前继续作为已登记过渡事实，不能静默改名。
成员选择与包适用性由root或消费方负责；Kernel不读取test role，不为test dispatcher建立另一套特权入口。

## 分层契约

目标上普通suite只依赖architecture-neutral environment/platform contract，不直接依赖QEMU、ISA debug-exit、
OVMF、`/dev/kvm`或host process API。当前`common_arch.c`作为x86-64 adapter可依赖architecture integration；
`wait_operation.c`的test syscall transport、`device.c`的runner progress类型和部分paging observation仍是已知
architecture依赖，新增代码不得无理由扩大。边界分为：

```text
测试case / suite
    -> production API和语义化测试seam
    -> 目标端integration environment/platform
        platform：CPU数量、guest image加载、时钟/进度观察、
                  reclaim和目标资源快照
        completion backend：finish、panic/fatal completion
    -> host启动器：firmware/image启动、watchdog、QMP、日志捕获、
                   expected count/marker/artifact验证
```

- environment保存profile、seed、iterations、bounded typed injection set、online CPU和progress；这些字段不能由
  QEMU backend 私自解释。
- platform adapter 实现目标架构必须提供的 guest loader、CPU/interrupt glue、reclaim drain 和资源读取。
- target backend只负责完成协议。当前QEMU backend使用`isa-debug-exit`；外部启动、watchdog、QMP和日志验证由
  Scaffold integration backend负责，不属于`integration_test_backend_t`。
- case 的 PASS/FAIL oracle 必须在 target 内成立。host 只验证完成 marker、退出类别、预算和 artifact 身份，
  不能把串口文本近似当作 kernel transaction 结果。
- Userspace Kernel ABI case只能构造public ABI输入并消费public typed result。Kernel dump、private symbol/source line、stack、内部日志和private
  layout只用于失败诊断；它们的存在、缺失、截断或可符号化程度不能改变case verdict。
- ABI case可以记录Debug/Release、compiler和artifact identity用于复现，但同一ABI identity必须使用同一语义预期，不得按Kernel构建类型选择
  不同成功条件、错误或字段解释。
- Typed completion与Kernel internal dump可以被host从同一物理transport捕获，但必须由独立schema owner、semantic-result owner、parser
  condition和verdict owner消费；停止CPU、terminal仲裁和sink写入仍由KARCH-010唯一terminal owner负责，复用基础`key=value`词法不建立
  schema或authority共享。
- Completion按自身public contract绑定真实run/source/target，只有完整有效结果可以形成PASS；不得从dump引用、退出或缺失错误补造成功。
  精确字段由对应结果owner拥有，不预建旧的authorization issuance、launch-commit proof或retry effect-set协议。
- Root启动case覆盖索引缺失/截断/溢出、source越界或替换、entry/保护/页级重叠、保留区间、预算和authority扩大；
  失败不得出现可运行partial root或embedded fallback。External root/member mutation须保持Kernel closure/artifact不变。
- 同一Kernel运行不同布局的root；main thread终止触发唯一全局terminal，非main线程单独退出不触发。
  异常退出、显式process退出、活跃后代、报告缺失/损坏与输出失败须有反例；报告格式先由真实退出实验确定。
- 后续程序复用ordinary public ABI及其capability、construction、mapping与effect测试。未知提交结果、timeout或process死亡
  不能证明未启动或effect已回收，也不能据此盲目重放。
- 当前runner只实现`min_cpus` topology skip并打印原因。新增非拓扑backend capability前，必须先扩展case/result
  contract以携带显式skip reason；backend不得静默删除case或把不适用计为PASS。

新增backend时保持同一profile、case名、seed、inject decision和完成行字段。当前没有统一integration receipt
对象；backend provenance由host launcher日志和milestone manifest记录。若未来增加统一receipt，不得改变case
语义或把host文本近似当作target oracle。

## Production Hook边界

Production源码中的观测点和fault decision统一通过`include/kernel/integration_test.h`中的语义化宏表达。启用
`QEMU_INTEGRATION_TEST`时，宏转发到`src/integration/hooks.c`的公共event/query dispatcher；普通
production构建中event编译为空、query编译为零，而且不求值参数、不保留dispatcher符号引用。

- Production调用点不得直接调用`qemu_test_*`或`integration_test_*`hook。
- Dispatcher只决定观测和fault是否启用；AHCI cleanup、scheduler unwind等私有后果继续由owner模块执行。
- IRQ、panic和scheduler commit hook必须保持nonblocking、allocation-free，不得扩大锁序或执行普通日志路径。
- `integration_test_run`、scheduler定向dispatch、AP partial-start静态分支、Phase 4计数和subsystem test backend属于
  mode/test-control API，不伪装成通用hook。
- Disabled宏不得使用会求值参数的inline function替代；否则production行为可能因测试参数表达式产生副作用。

Repository CheckSpec中的integration hook boundary Gate防止production调用点重新绕过该入口。

## 后端（Backend）使用指南

### QEMU TCG

QEMU TCG 是默认可移植自动 Gate。它负责启动固件/镜像、捕获 serial/QMP、实施 host watchdog，并把 target
的 `finish`/`panic_exit` 映射到 `isa-debug-exit`。QEMU 设备模型通过只构成该模型的软件证据。

### QEMU KVM

KVM复用同一QEMU backend和测试profile，只改变accelerator。当前runner已验证`/dev/kvm`权限，但尚未完整记录
host CPU、kernel/KVM和QEMU版本，因此KVM运行不是完整可归档evidence lane。补齐provenance前它只适合高速SMP
stress，不能代替固定TCG Gate，也不能被描述为真机证据。

### 真机

真机 backend 必须提供可自动判定的有界完成通道，例如保留串口协议、测试专用 PCI/PIO mailbox、BMC 或
受控 reboot reason。禁止要求人工读取最后一行后宣告 PASS。receipt 至少记录机器标识、firmware、CPU、
拓扑、设备清单、镜像 hash 和 watchdog/reset 原因。真机通过不能倒推 simulator 或 QEMU model 已覆盖。

### Simulator

架构 simulator backend 应把 simulator stop/exit API 适配到相同 `finish`/`panic_exit` 分类，并记录 simulator
版本、machine model 和扩展集合。若 simulator 缺少中断、MMU、cache coherence 或设备能力，对应 case 必须
显式 skip，不能用 host helper 模拟缺失 transaction 后计为 integration PASS。

### Hosted

hosted backend 只适用于 production core 本身已有 platform abstraction 的模块。它必须链接同一 production
实现和 transaction，不得建立第二套“等价”队列、capability table、wait 或 rollback。hosted 环境绕过
ring transition、MMU、IPI 或真实 interrupt delivery 时，profile 名和证据说明必须明确这些缺口；它不能
替代 target integration profile。

## C 文件最小模板

复制以下结构到`src/integration/tests/<module>.c`，全局替换`MODULE`/`module`，并只保留真实需要的include。
模板只使用当前存在的通用接口。resource account、fault disarm和对象teardown必须调用被测模块自己的production
API，不得虚构platform aggregate helper。

```c
#include <integration/framework.h>
#include <integration/platform.h>

#include <errno.h>
#include <kernel/wait_operation.h>
#include <mm/buddy.h>

typedef struct module_fixture {
	/* teardown所需且由测试拥有的object、handle和thread全部记录在这里。 */
	uint64_t page_baseline;
	size_t wait_operation_baseline;
	bool resource_acquired;
} module_fixture_t;

static int module_fixture_create(module_fixture_t *fixture) {
	*fixture = (module_fixture_t) {0};
	fixture->page_baseline = buddy_allocated_pages();
	fixture->wait_operation_baseline = wait_operation_pending();

	/* 通过production API取得资源，并立即设置ownership标志。 */
	return 0;
}

static void module_fixture_destroy(module_fixture_t *fixture) {
	/* 先解除模块fault seam，再只释放实际取得的资源。 */
	if(fixture->resource_acquired) {
		module_production_resource_release();
		fixture->resource_acquired = false;
	}
}

static int module_fixture_closed(const module_fixture_t *fixture) {
	if(!integration_test_platform_drain_reclaim(fixture->page_baseline))
		return -ENOMEM;
	if(buddy_allocated_pages() != fixture->page_baseline)
		return -ENOMEM;
	if(wait_operation_pending() != fixture->wait_operation_baseline)
		return -EBUSY;
	return 0;
}

static int64_t module_fixture_finish(module_fixture_t *fixture, int result) {
	module_fixture_destroy(fixture);
	int close_result = module_fixture_closed(fixture);
	/* 保留具体cleanup错误，不能掩盖尚未释放的ownership。 */
	return close_result != 0 ? close_result : result;
}

static int64_t test_module_success(void) {
	module_fixture_t fixture;
	int result = module_fixture_create(&fixture);
	if(result != 0) return module_fixture_finish(&fixture, result);

	/* 执行并验证真实production transaction。 */
	result = module_production_operation();
	return module_fixture_finish(&fixture, result);
}

static int64_t test_module_rollback(void) {
	module_fixture_t fixture;
	int result = module_fixture_create(&fixture);
	if(result != 0) return module_fixture_finish(&fixture, result);

	module_test_fault_arm(MODULE_TEST_FAULT_AFTER_RESERVE);
	result = module_production_operation();
	if(result == -ENOMEM && module_test_fault_was_hit(
			MODULE_TEST_FAULT_AFTER_RESERVE))
		result = 0;
	else if(result == 0)
		result = -EINVAL;

	return module_fixture_finish(&fixture, result);
}

static const integration_test_case_t module_tests[] = {
	{ "module_success", test_module_success, 1 },
	{ "module_rollback", test_module_rollback, 1 },
};

const integration_test_suite_t integration_test_module_suite = {
	.name = "module",
	.tests = module_tests,
	.test_count = sizeof(module_tests) / sizeof(module_tests[0]),
};
```

constructor每取得一项资源立即记录ownership flag；destructor必须接受任意partial construction。对特定资源
类别逐项保存baseline，不能只用一个无法解释的合计数。例如module使用waiter、capability slot和quota时，
fixture应通过该模块的production accounting API保存并分别比较：

```c
fixture->waiter_baseline = module_resource_usage(account, RESOURCE_WAITERS);
fixture->cap_baseline = module_resource_usage(account, RESOURCE_CAPABILITIES);
fixture->quota_baseline = module_resource_usage(account, RESOURCE_QUOTA);
```

全局 runner 继续检查整轮 page 和 pending wait-operation 闭合；case-local baseline 用于把泄漏定位到 owner。
`wait_operation_pending()` 不是 waiter resource account 的替代品，两者都适用时必须同时检查。

## NASM 精确模板

文件名：`src/arch/<arch>/bin/integration/<module>/<image>.nasm`。以下是 x86-64 flat image 的最小模板；
其他架构保持同一 syscall/result 语义，但使用自己的 entry ABI。

```nasm
BITS 64
ORG 0x400000

%define SYSCALL_PROCESS_EXIT 3
%define MODULE_OPERATION 0x7f000000 ; replace with the production syscall number

start:
	and rsp, -16

	; Build the production ABI descriptor exactly as a real caller does.
	mov rax, MODULE_OPERATION
	; Set rdi, rsi, rdx, r10, r8 and r9 as required by the production ABI.
	int 0x80
	test rax, rax
	jnz failed

	xor edi, edi
	jmp exit

failed:
	mov edi, 101                 ; stable image-specific failure code
exit:
	mov rax, SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
```

- image 只构造真实 ABI 输入、调用 production syscall 并返回稳定结果；复杂 oracle 和 ownership 留在 C
  fixture。
- 不得在 NASM 中重写 kernel transaction、伪造 publication/ack 或直接修改 kernel-owned control memory。
- failure code 在该 image 内稳定且文档化；不得把所有分支都压成无法定位的同一失败码。
- 构建系统应递归发现该目录的 `.nasm`，输出保持在 object tree；源码树不得留下生成的 `.bin`。

## 测试套件（Suite）与配置（Profile）注册

模块文件只导出一个suite。集中catalog声明suite，并通过suite列表组合profile。focused profiles由catalog中的
runtime profile表选择，manifest的profile id只选出执行profile。新增focused profile必须同步catalog profile表、
runner expected count和对应Gate。

运行参数与构建身份必须分开：seed、iterations、named injection selection、profile选择和测试数据不应继续新增到`OBJ_VARIANT`。
当前runtime manifest已经选择focused profile，让多个运行复用同一个canonical integration kernel hash。只有architecture、
production/integration personality、debug/release和compiler验证矩阵保留为构建边界。

`src/integration/catalog.c` 当前使用以下形状：

```c
#include <integration/framework.h>

extern const integration_test_suite_t integration_test_module_suite;

static const integration_test_suite_t *const active_suites[] = {
	/* 已有active suites继续保留在这里。 */
	&integration_test_module_suite,
};

static const char *const active_order[] = {
	/* 为所有active test name保持稳定重放顺序。 */
};

static const integration_test_suite_t *const module_suites[] = {
	&integration_test_module_suite,
};

static const integration_test_profile_t module_profile = {
	.name = "module",
	.suites = module_suites,
	.suite_count = sizeof(module_suites) / sizeof(module_suites[0]),
	.ordered_test_names = NULL,
	.ordered_test_count = 0,
	.final_pass = NULL,
};

const integration_test_profile_t *integration_test_catalog_selected_profile(void) {
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	if(!config) return NULL;
	switch(config->profile_id) {
		case INTEGRATION_TEST_PROFILE_ACTIVE:
			return &active_profile;
		case INTEGRATION_TEST_PROFILE_MODULE:
			return &module_profile;
		default:
			return NULL;
	}
}
```

Active profile必须维护完整`active_order`和可选aggregate-only `final_pass` oracle，以保持seed replay；module fixture和case实现不得进入
catalog。Focused profile用于快速定位，不能替代active aggregate。Target catalog通过runtime profile表按manifest `profile_id`选择同一个
`integration_test_profile_t`；profile语义不是QEMU capability。调用语法示例为：

```sh
./scaffold debug qemu-integration
./scaffold debug qemu-active-device
./scaffold debug qemu-endpoint
./scaffold debug qemu-wait-operation
./scaffold debug qemu-phase6-waitset
./scaffold debug qemu-phase6-call-completion
```

新增focused profile时必须更新`scaffold.toml`中的transaction profile声明，并接入唯一typed guest catalog owner。当前
`src/integration/manifest.c`、`src/integration/catalog.c`、`tools/scaffold/catalog.py`和`tools/scaffold/integration_manifest.py`的profile镜像是
`doc/status/current.md`登记的偏差，不是四个owner；收敛前必须同步更新并由repository check证明闭集一致。不得从示例列表推导inventory，也不得
把backend-neutral C contract描述成已有多backend矩阵。

## 测试夹具（Fixture）所有权

- 每个 case 的 fixture 是该 case 创建的 process、thread、handle、mapping、endpoint、wait registration、
  device claim、IRQ binding 和 fault arm 的唯一测试 owner。
- production object 的实际 owner/refcount 规则不因测试而改变。fixture 只记录测试负责释放的 reference，
  不直接清零内部状态。
- setup 失败也必须走同一 teardown；用单一 cleanup path 或完整 fixture destructor，不能依赖 runner 下一轮
  回收污染。
- teardown 顺序遵循 production lifecycle：停止 producer，取消/完成 wait，join/reap，关闭 child handle，
  撤销 mapping/claim，最后释放 parent/account。
- 跨 case 共享 mutable fixture 禁止。只读 image bytes、常量 descriptor 和显式 boot-global production
  service 可以共享；case 必须保存其使用前后的可观测 baseline。
- 测试创建的 synthetic hardware/resource 必须由 platform fixture owner 注册和撤销，并明确标为 test-only；
  case 不得把 QEMU 默认设备存在性当作隐式 fixture。

## 故障注入接缝（Seam）

fault seam 位于 production transaction 的真实危险边界，命名表达语义而不是测试名：

```c
typedef enum module_test_fault {
	MODULE_TEST_FAULT_NONE = 0,
	MODULE_TEST_FAULT_AFTER_RESERVE,
	MODULE_TEST_FAULT_BEFORE_PUBLISH,
} module_test_fault_t;

#ifdef QEMU_INTEGRATION_TEST
void module_test_fault_arm(module_test_fault_t fault);
bool module_test_fault_was_hit(module_test_fault_t fault);
void module_test_fault_boundary(module_test_fault_t fault);
#else
static inline void module_test_fault_boundary(module_test_fault_t fault) {
	(void)fault;
}
#endif
```

当前代码以`QEMU_INTEGRATION_TEST`同时选择target integration personality和部分semantic seams。目标上应拆为
backend-neutral integration/seam capability与QEMU completion backend selection；该拆分尚未实现。新增seam应使用
模块语义命名，不得新增`qemu_test_*`语义名称，并应记录未来宏迁移所需的边界。

production transaction 只在真实边界调用零语义 seam：

```c
result = module_reserve(&transaction);
if(result != 0) return result;

module_test_fault_boundary(MODULE_TEST_FAULT_AFTER_RESERVE);

result = module_publish(&transaction);
if(result != 0) {
	module_rollback(&transaction);
	return result;
}
```

- production-disabled seam 必须为空且不改变布局、锁序、返回值或时序要求。
- arm 是 one-shot 或由 `(seed, point, sequence)` 确定；case 必须验证 seam 实际命中。
- 每个 fault case 同时验证预期 errno/result、publication 可见性、rollback 和资源 baseline。
- allocator wrapper 只能注入真实 allocator 调用失败；不得跳过 transaction 后手工构造“等价”状态。
- 禁止测试侧 parallel approximation：不得复制 reserve/commit/rollback、wait registration、capability move、
  service publish 或 device claim 算法。若 production transaction 不可观测，应增加语义化 observation seam，
  而不是实现第二套 transaction。

## 编写者检查清单

- [ ] 每个catalog suite只有一个`src/integration/tests/<module>.c` owner；退役lane不残留条件构建或私有hook。
- [ ] 所有 target NASM 位于 `src/arch/<arch>/bin/integration/<module>/`，没有源码树 `.bin`。
- [ ] case 名稳定、唯一、描述 invariant；`min_cpus` 是真实最小拓扑。
- [ ] suite从模块文件导出；需要focused profile时同步catalog runtime profile表、expected count和Gate，需要active
  acceptance时同步`active_suites`与`active_order`。
- [ ] focused profile 的 expected count、required marker 和 skip policy 已更新。
- [ ] 普通suite不直接调用QEMU、KVM、QMP或host API；新增architecture直接依赖已有明确理由和收敛计划。
- [ ] QEMU 只是 backend；KVM、真机、simulator、hosted 的证据边界没有混写。
- [ ] fixture 明确拥有每个 handle/object/thread/mapping/registration/fault arm。
- [ ] setup 的每个失败出口都会 teardown，teardown 顺序符合 production lifecycle。
- [ ] case 前后比较适用的 resource accounts、buddy pages 和 pending wait-operation。
- [ ] runner 的 iteration/final baseline 仍启用，case-local 检查没有替代全局检查。
- [ ] fault seam 位于真实 production transaction 边界，production-disabled 时为空。
- [ ] fault case 证明 seam 命中，并验证错误、rollback、publication 和资源闭合。
- [ ] 没有 production transaction、userspace service 或 scheduler/wait path 的平行近似实现。
- [ ] 当前`min_cpus` skip原因准确；新增非拓扑capability前已先扩展显式skip reason contract。
- [ ] 当前QEMU lane记录seed/profile/backend；未来backend接入后保持相同case语义并补齐provenance。
- [ ] 运行 focused profile、active aggregate、`git diff --check` 和适用 artifact Gate。
- [ ] 文档只声明实际运行过的 backend/topology；QEMU/KVM 不冒充真机或 simulator 证据。
