# Storage Runtime长期主线

状态：`CONFIRMED`

确认范围：阶段顺序、顶层职责决策、阶段目标/退出Gate和全局停止条件；精确ABI、wire、算法、数值及tool contract不在确认范围内。

本文只冻结从EFI candidate transport到真实storage-backed userspace的长期阶段顺序、职责依赖、阶段退出Gate和停止条件。它不是当前执行清单；
只有`doc/status/current_todo.md`可以激活当前阶段。精确状态机、ABI编号、wire、identity encoding、密码学算法、BDF/RID、resource budget和
hardware sequence必须在进入实现前由独立`CONFIRMED` ABI/implementation contract冻结。详细历史规划输入见
`doc/archive/storage-runtime-mainline-planning.md`，不得直接作为实现contract。

## 确认决策

- 首个block backend是隔离的独立次级ICH9 AHCI readonly consumer；第二个backend在Storage/VFS和native runtime MVP后使用modern
  virtio-blk readonly consumer。
- Production artifact不包含builtin driver image。EFI只交接由外层policy绑定的sealed candidate；首验证器是丰富信任判断的唯一初始入口。
- Kernel引导执行闭包只包含首验证器精确code、fixed launch description、root-policy description、sealed candidate views和enumerated
  minimal capability plan。Firmware service、manager、driver、block/filesystem provider及其依赖图不在该闭包。
- 第一版disk layout是GPT加单个readonly FAT32 partition；production manifest验证成功后才能启动storage-backed Native Image。
- Kernel只拥有不可绕过的process/memory/capability/IPC、device resource、DMA/IOMMU、interrupt和revoke safety mechanism；block、partition、
  filesystem、VFS、fd和service policy均在Ring 3。
- 无IOMMU时首个DMA consumer拒绝claim，不提供`TRUSTED_UNISOLATED` fallback。

## 最终路径

```text
EFI-accessible sealed candidate set
    -> kernel handoff validation
    -> VT-d deny-all and boot-required fault readiness
    -> first verifier and verified launch authorizations
    -> firmware/device/service managers after first-thread commit
    -> claim-bound Ring 3 AHCI driver
    -> readonly block service
    -> GPT partition provider
    -> readonly FAT32 provider
    -> sealed file view
    -> signed production manifest verification
    -> Native Image parse and spawn
    -> VFS namespace/open
    -> process-local runtime fd table
    -> ordinary storage-backed service/application
```

阶段编号描述开发依赖，不改变上述runtime ordering：scheduler和首验证器首线程只在boot-required isolation foundation已ready后启动。

## 工作纪律

- 一次只激活一个大型机制阶段；当前阶段未通过完整Gate前不并行展开下一大型机制。
- 新experimental ABI只由当前consumer真实需求反推，不预留通用字段、callback registry、`void *` payload或假想backend。
- Start/enable/publish前失败回滚到基线；commit后失败进入typed terminal、quarantine、reconcile或fail-stop。
- 无法证明requester deny-all、IOTLB completion、bus-master disable、source quiesce、signature validity或resource ownership时fail closed。
- Production/integration artifact、disk、manifest、payload、key和repository identity独立绑定，不得混称或隐式耦合。

## 阶段0：首验证器与Candidate Transport

目标：建立外层认证的首验证器fixed launch、root policy、sealed candidate handoff和verified launch authorization；不把manager、driver或storage
provider放入kernel引导执行闭包。

退出Gate：

- Kernel只验证candidate extent、page ownership、immutability、首验证器identity、launch range和enumerated initial capability plan。
- 首验证器独占envelope/member/signature/key domain/system identity/generation/dependency/configuration解释，并请求kernel签发不可扩权授权。
- Manager只选择candidate、决定顺序并消费授权；来源路径、签名有效或manifest存在不直接授予execution/hardware authority。
- 缺失、冲突、超限、未认证或stale generation均fail closed，不回退为任意ESP file execution或宽embedded closure。

## 阶段1：VT-d Deny-All Activation

目标：在任何requester attach、DMA mapping或bus master enable前，为全部enumerated requester建立deny-all translation和fault readiness。

退出Gate：root/context installation、IOTLB completion、translation-enable readback、fault persist-before-ack、overflow/drain failure、pre-commit
rollback及post-commit sticky quarantine均由typed receipt证明；本阶段不attach AHCI requester。

## 阶段2：DMA/IOVA与AHCI Claim

目标：只实现首个AHCI consumer所需的page pin、bounded IOVA、directional permission、requester attach、safe-group validation和claim-bound effect。

退出Gate：bus master最后开启；revoke先阻止driver access/new I/O，再disable/readback bus master、quiesce/reset、block/detach requester、完成IOTLB，
最后才unmap/unpin。无法证明DMA停止时保留pins并quarantine/fail-stop。

## 阶段3：Ring 3 AHCI与Readonly Block Service

目标：启动claim-bound AHCI driver和独立block provider，只提供有界single-sector readonly request。

退出Gate：真实DMA只能访问已pin/mapped page；driver/manager death、timeout、IOMMU fault及reset failure均只有一个terminal result；restart分别
创建新Deployment、Process、Claim、Provider READY、Publication、Session、domain和IOVA namespace，不比较或继承跨owner incarnation。

## 阶段4：GPT Partition View

目标：Userspace GPT provider从block session生成bounded readonly partition view，不把partition parser或policy放入kernel/driver。

退出Gate：覆盖protective MBR、header/table bounds、CRC、overlap、duplicate identity、disk-generation change及provider death。

## 阶段5：Readonly FAT32 File View

目标：Userspace filesystem provider在GPT view上提供bounded readonly directory/file view；不实现write、repair或通用VFS。

退出Gate：覆盖BPB/FAT/cluster-chain/size/name/loop/overflow/corruption反例；filesystem只能访问授予的partition view。

## 阶段6A：Signed Manifest Verifier

目标：受权userspace verifier验证production manifest，生成绑定exact manifest、payload、system/key epoch及capability plan的验证结果，并请求
kernel签发一次性、不可扩权的已验证启动授权；verifier自身不签发authority。

退出Gate：具体envelope、algorithm、canonicalization、key ownership、rollback floor和identity encoding已由独立contract确认；mutation、unknown
field、duplicate、stale epoch及parser/tool failure全部fail closed。

## 阶段6B：Storage-Backed Spawn

目标：从sealed filesystem view构造Native Image和production-shared Spawn transaction，不增加storage-specific kernel syscall或旁路loader。

退出Gate：candidate bytes、final executable image、entry/context和capability plan全部绑定同一授权；parse/load/spawn failure不发布partial process、
publication或authority。

## 阶段7：Production Service迁移与多Payload

目标：将普通service/application迁到storage-backed启动，并证明bootstrap transport、运行期storage和service supervision职责分离。

退出Gate：service dependency/restart有界；旧Deployment、Provider READY、Publication或Session incarnation不被新Process接管；production
bootstrap不演变成文件数据面代理或第二Registry。

## 阶段8A：VFS Namespace、Mount与Open

目标：建立Ring 3 namespace、mount、bounded lookup和open control plane；open成功后返回backend session，后续I/O不经过中央VFS。

退出Gate：从真实AHCI disk mount FAT32并启动应用；VFS death不夺取已打开backend authority；provider restart分别产生新Process、Provider
READY和backend Session incarnation，Registry重新发布时使用新Publication incarnation。

## 阶段8B：Runtime FD与同步包装

目标：建立process-local fd table和最小`open/read/close`包装，底层保持capability/session及可扩展async protocol。

退出Gate：close先移除fd entry再close capability；spawn只显式继承选定fd/capability；fd table不进入kernel或中央VFS。

## 阶段9：Native Runtime与基础工具MVP

目标：提供allocator、thread/futex wrapper、fd/file/console I/O、argv/environment、time/random、error mapping和最小command runner/diagnostic tools。

退出Gate：普通storage-backed app只使用正式runtime和capability/session；不依赖integration seam、active exec、pager、dynamic linking或复杂shell。

## 阶段10：Virtio-blk第二Backend

目标：以第二个真实modern virtio-blk readonly consumer验证DMA/block/filesystem/VFS上层不依赖AHCI私有状态，只扩展该consumer证明需要的
resource、PCI transport和queue surface。

退出Gate：同一disk image经AHCI和virtio产生相同file/payload identity；上层无backend分支；每个claim generation使用独立domain、IOVA
ledger和fault identity；unknown identity或unsupported feature fail closed。

## 全局停止条件

出现以下任一项时停止当前阶段并回到对应architecture/roadmap/ABI owner review：

- 需要扩大kernel引导执行闭包、引入kernel VFS或让manager成为第二信任验证器。
- 需要无IOMMU fallback、raw BDF/PCI config、driver自报requester authority或无法证明DMA/fault quiescence。
- 需要write、journal repair、pager、dynamic linking、active exec、通用scatter/gather、MSI-X或多queue才能完成更早阶段。
- 需要弱化现有resource/page/capability/artifact baseline，或具体密码学/identity/license无法独立审计。
