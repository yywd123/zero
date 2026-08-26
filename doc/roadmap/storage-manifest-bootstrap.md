# Storage 与 Manifest Bootstrap

状态：`CONFIRMED`

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

本专题先解决测试运行参数不应继续生成kernel artifact的问题。它不提前实现完整硬盘VFS、block service、任意文件路径、
native image filesystem loader或生产环境的测试控制能力。

## 目标

首个纵切从EFI system partition固定路径读取一个有界、experimental的integration manifest：

```text
UEFI Simple File System
    -> \EFI\ZERO\TEST.MF
    -> EFI-provider-owned pages
    -> explicit boot-environment resource
    -> integration runtime configuration
```

manifest只控制integration artifact中的seed、iterations、named injection selection和后续runtime suite selection。它不包含地址、
function pointer、capability handle、native image bytes、任意路径或绕过production/integration隔离的请求。

## 构建边界

以下维度继续形成独立artifact：

- architecture。
- production/integration personality。
- debug/release。
- compiler validation matrix。

seed、iterations、named injection selection、suite selection和测试数据迁移为runtime manifest identity。迁移完成的每个运行矩阵必须
绑定相同kernel hash，并分别记录manifest和userspace payload hash。

在manifest尚未覆盖的宏仍参与预处理期间，现有variant继续隔离；不得混用不同宏object。每迁移一个字段，才允许从
`OBJ_VARIANT`和C预处理定义中删除对应维度。

## Experimental Manifest

Experimental格式是最大64 KiB的ASCII `key=value`记录流。Base metadata包含profile、iterations、seed和`inject=[name,...]`；
`cfg.*`保留为可跳过的扩展配置命名空间。key、value、总payload和整数解析都必须有界；base key不得重复，未知顶层key必须拒绝，
避免拼写错误静默改变运行行为。该格式不是已发布的独立schema版本。

该experimental格式不承诺自校验或认证。host runner记录manifest SHA-256用于证据绑定；未实现freestanding verifier前，不在manifest内部
放置会造成虚假安全保证的digest字段。

当前实现与payload生命周期限制只见`doc/implementation/storage-manifest-bootstrap.md`及`doc/status/current.md`；本文不镜像完成度。

## 所有权与安全边界

- 仅EFI provider可使用EFI filesystem protocol；generic boot environment、PMEM、VFS和integration code不得保留EFI handle。
- Provider必须把有界读取的页独占copy登记为明确boot resource；语义验证由integration parser完成。通用release协议建立前，该resource
  不得提前进入buddy或转移给无关consumer。
- boot environment只交接opaque bytes和resource ownership，不解析test policy。
- integration parser是唯一解释manifest的消费者，失败必须使integration artifact明确FAIL，不得静默回退到不同配置。
- production boot不读取`TEST.MF`，不获得integration test capability，也不加载fault-injection payload。

## 退出条件

1. 同一个active integration kernel可接受不同seed、iterations和named injection selection，而不改变kernel hash。
2. QEMU runner在ESP放置manifest，并在receipt、boot dump和Scaffold manifest中记录其hash。
3. guest验证manifest总大小、record边界、重复/未知key和字段范围，并输出实际配置。
4. 现有completion、panic、timeout和artifact Gate保持成立。
5. static Gate确认EFI filesystem依赖没有离开provider，manifest没有成为通用任意文件加载接口。

## Deferred

- 长期主线顺序先完成隔离次级ICH9 AHCI、GPT+FAT32、signed production manifest和storage-backed Native Image spawn，
  具体长期阶段和Gate见`storage-runtime-mainline.md`。
- VFS namespace、mount、fd和runtime read/close在上述file-view纵切之后推进；write在首个只读MVP后由真实需求触发。
- manifest-controlled任意userspace code执行。
- 用户可写测试控制面；完整跨bootstrap anti-rollback仍等待Secure Boot/TPM或等价外部不可回滚状态。

真实运行期存储路线仍是：

```text
block device -> VFS/file object -> read-only memory object -> memory slice -> userspace/init
```

它在首个DMA block consumer闭环后推进，不能由EFI启动期文件读取替代。EFI读取只可作为启动循环的bootstrap bundle transport：EFI把ESP上的
有界bundle作为opaque boot resource交给kernel；kernel只验证handoff范围、所有权、不可变shape和外层绑定的首验证器/root policy，再包装为
sealed `memory_object`。Bundle/member的签名、密钥域、generation、依赖和profile只由首验证器及其后继受权验证器解释；
`device_manager`只选择candidate并消费已验证启动授权。该transport不构成通用filesystem、block service或运行期文件读取接口。

## KARCH-007验证职责同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- EFI和storage只提供sealed candidate transport；首验证器是system component信任判断的唯一初始入口，设备管理器只选择driver candidate并
  消费已验证启动授权。
- 内核引导执行闭包不包含设备管理器、驱动、block/VFS或完整storage依赖图；只包含首验证器、固定启动描述、根策略描述、候选
  只读视图和使验证器能请求内核签发有界启动授权的最小能力。
- EFI候选和storage候选最终复用同一用户态验证接口。包来源、路径或介质不授予执行权；验证成功也只产生绑定精确字节和能力计划
  的一次性启动授权。

该bundle transport的后续contract必须冻结locator、envelope/member wire、最大长度、物理页所有权、signature/keyring/generation
policy、candidate到memory_object的转换和失败处理。当前实现若仍包含更宽embedded closure，只能作为`doc/status/current.md`登记的架构偏差，
不得作为后续contract前的认可fallback或继续扩张。
