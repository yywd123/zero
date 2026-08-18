# Storage 与 Manifest Bootstrap

状态：`CONFIRMED; EFI MANIFEST SLICE AND SUPERVISOR SPAWN IMPLEMENTED; STORAGE MAINLINE ACTIVE`

KARCH-007同步修订状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

本专题先解决测试运行参数不应继续生成kernel artifact的问题。它不提前实现完整硬盘VFS、block service、任意文件路径、
native image filesystem loader或生产环境的测试控制能力。

## 目标

首个纵切从当前EFI system partition固定路径读取一个有界、experimental的integration manifest：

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

当前experimental格式是最大64 KiB的ASCII `key=value`记录流。base metadata包含profile、iterations、seed和`inject=[name,...]`；
`cfg.*`保留为可跳过的扩展配置命名空间。key、value、总payload和整数解析都必须有界；base key不得重复，未知顶层key必须拒绝，
避免拼写错误静默改变运行行为。该格式不是已发布的独立schema版本。

该experimental格式不承诺自校验或认证。host runner记录manifest SHA-256用于证据绑定；未实现freestanding verifier前，不在manifest内部
放置会造成虚假安全保证的digest字段。

当前已实现有界KV parser、EFI固定路径读取、boot resource handoff、seed/iterations/named injection selection/profile导入、固定
userspace payload identity/size/SHA-256、外置payload handoff及Ring 3 supervisor spawn。Payload仍是boot-lifetime opaque
resource，没有通用provider release协议；真实runtime storage provider按后续主线实现。

## 所有权与安全边界

- 仅EFI provider可使用EFI filesystem protocol；generic boot environment、PMEM、VFS和integration code不得保留EFI handle。
- provider把有界读取的页独占copy登记为明确的boot resource；语义验证由integration parser完成。当前resource保留到boot
  lifetime结束，后续payload生命周期工作再定义通用release协议。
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

- 当前主线已确认先完成隔离次级ICH9 AHCI、GPT+FAT32、signed production manifest和storage-backed Native Image spawn，
  具体阶段和Gate见`../implementation/storage-runtime-mainline.md`。
- VFS namespace、mount、fd和runtime read/close在上述file-view纵切之后推进；write在首个只读MVP后由真实需求触发。
- manifest-controlled任意userspace code执行。
- 用户可写测试控制面；完整跨bootstrap anti-rollback仍等待Secure Boot/TPM或等价外部不可回滚状态。

真实运行期存储路线仍是：

```text
block device -> VFS/file object -> read-only memory object -> memory slice -> userspace/init
```

它在首个DMA block consumer闭环后推进，不能由EFI启动期文件读取替代。EFI读取只可作为启动循环的bootstrap bundle transport：
EFI把ESP上的有界bundle作为opaque boot resource交给kernel。Kernel只验证handoff范围、所有权和受bootstrap policy绑定的
`device_manager` identity，再包装为sealed `memory_object`；bundle/member的签名、密钥域、generation、依赖和profile由
`device_manager`公共验证路径处理。它不构成通用filesystem、block service或运行期文件读取接口，也不替代AHCI/virtio driver。

## KARCH-007验证职责同步候选

状态：`CONFIRMED; EFFECTIVE SINCE 2026-08-18 JOINT PACKAGE FINAL CONFIRMATION`

- KARCH-007最终确认时，本候选取代上文由`device_manager`统一验证bundle签名、依赖和profile的职责。EFI和storage只提供封印候选
  transport；首验证器是系统构件信任判断的唯一初始入口，设备管理器只选择驱动候选并消费已验证启动授权。
- 内核引导执行闭包不包含设备管理器、驱动、block/VFS或完整storage依赖图；只包含首验证器、固定启动描述、根策略描述、候选
  只读视图和使验证器能请求内核签发有界启动授权的最小能力。
- EFI候选和storage候选最终复用同一用户态验证接口。包来源、路径或介质不授予执行权；验证成功也只产生绑定精确字节和能力计划
  的一次性启动授权。

该bundle transport的后续contract必须冻结locator、envelope/member wire、最大长度、物理页所有权、signature/keyring/generation
policy、candidate到memory_object的转换和失败处理。在此contract冻结并实现前，继续使用embedded bootstrap closure。
