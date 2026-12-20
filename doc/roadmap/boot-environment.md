# Boot Environment分层与后续路线

状态：`CONFIRMED`

确认范围：长期Boot Environment、指定bundle的root启动模型与固件服务职责。明确标为`PROPOSED`的字段级候选不在确认范围内。

当前状态机、provider边界和已知限制见`doc/implementation/boot-environment.md`；当前偏差与验证结果见`doc/status/current.md`，发布证据边界见
`doc/gates/boot-firmware.md`。历史重构输入见`doc/archive/boot-environment-migration.md`，不得作为当前事实源。

## 确认边界

- Boot environment只拥有provider-neutral的有类型范围、owner、addressability、cache class、firmware lifecycle、resource ledger和不可逆
  handoff transaction；它不是根策略、构件目录、service locator、device graph、driver registry或丰富配置语言。
- Query authority只在同步consumer callback的动态作用域内有效；consumer必须在成功返回前把长期需要的事实导入自身owner，不得保存
  provider-private pointer、protocol handle或过期query context。
- Firmware departure前必须seal allocation并冻结最终memory-map所依赖的boot-owned ledger；`boot_env_finalize()`成功后query关闭、firmware
  exit、最终memory facts和ownership handoff均不可回退。
- Boot environment只交付immutable firmware-table snapshot、启动关键typed facts和有界opaque candidate。完整ACPI/AML、device matching、
  manifest/signature policy、service selection及driver lifecycle属于userspace。
- 启动者指定bundle；Kernel读取其中有界启动索引并拉起唯一root。无需先认证bundle，也不要求首验证器。
  Boot environment只交付bounded、R-only、non-executable immutable input，seal不表示认证。Kernel将索引按不可信数据校验，
  不解释依赖、role、member选择、签名或rich policy。具体authority与终结边界由KARCH-007/012拥有。
- 当前接口、实现、偏差和Gate证据分别由公共header、`doc/implementation/boot-environment.md`、`doc/status/current.md`和
  `doc/gates/boot-firmware.md`拥有；roadmap不记录文件布局、容量、当前完成度或执行TODO。

## Root Bundle边界

状态：`CONFIRMED`

- Production、integration、debug和recovery使用同一Root Bundle envelope与transport contract；共同格式不表示共同成员、authority、mode或
  artifact identity。
- Boot environment只交付opaque、bounded、R-only、non-executable sealed Root Bundle view，并验证extent、ownership、addressability和seal；
  不读取member、role、dependency、test plan、manifest policy或capability plan。
- Kernel只读取基本索引并启动root（`init`），不要求任何额外member存在。Root解释其余bundle内容，并通过普通public Kernel ABI
  创建、装载和授权后继程序；验证、签名、依赖与service选择由root自定，不进入Kernel closure或embedded fallback。
- 精确Kernel closure与外部component/Root Bundle identity分别记录；外部内容变化不得反向选择或改变Kernel source、generated input、configuration、
  link member或artifact语义。

## Root镜像装载器候选契约

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

本节记录"Kernel如何加载第一个userspace可执行映像"的候选契约。当前实现与之不符，偏差登记为`DEV-007`，
关闭动作由`../status/current_todo.md`跟踪。本节只规定装载器的职责与拒绝语义，不规定具体工具、构建步骤或产物布局。

### entry与layout的authority来源

- 该映像是指定bundle中的root，不要求验证器身份或已认证外层。Entry、layout与source extent由基本启动索引描述，
  Kernel独立校验映射安全、范围、保留区间与资源预算；输入描述不是安全证明，也不能授予超出平台边界的authority。
- Kernel不拥有可执行格式白名单；格式解释与索引生产属于打包方。受限ELF可继续作为Zero自有打包器的输入格式，
  不成为其他bundle打包方必须使用的格式。
- 布局事实由外置索引唯一交付，Kernel不得include从root链接产物生成的布局、大小或内容identity。
  当前编译期绑定与ELF符合性验证属于待迁移实现，见`../implementation/elf-image-loading.md`和R5。
- Bootstrap地址由启动索引请求，Kernel验证范围、创建并填充bootstrap页后通过`initial_argument0`交给userspace；
  不采用binfmt内部自述，也不授予索引任意capability安装权。

### 格式白名单与拒绝规则的 owner

当前ELF符合性实现的字段级判据由`../implementation/elf-image-loading.md`维护，不代表新的Kernel格式契约。
Root启动索引的字段级schema由R5a建立唯一implementation owner；本节只固定职责与安全要求：

- 打包器必须产生可直接映射的启动描述；Kernel不做ELF解析、动态链接或重定位。需要这些处理的输入由打包方预处理，
  后续成员的格式处理则由root完成。
- 拒绝规则必须**有界且在任何映射之前完成**，且每个上界都要有显式数值与唯一 owner，不得留成散落常量
  （当前 `src/kernel/production_init.c` 的 128 KiB 与 `scripts/check-root-image.py` 的同名上限
  就是这样一对）。
- stack 区间、bootstrap block 区间与初始 `rsp` 所在页必须作为显式保留区间输入，任何段不得与其相交；
  否则 `map_fixed` 会因 `EEXIST` 失败并 panic。
- 段保护由启动描述枚举，并由Kernel独立验证W^X、合法位与页级映射安全。
- 格式判据归描述生产者；现有ELF反例需要分类迁移，映射安全反例保留在Kernel测试，格式反例迁入打包器测试，
  不以删除Kernel parser为由丢失两类证据。
- `.data`/`.bss` 为 0 的约束因段级映射而不再必需；**`.relocations==0` 仍由装载器能力决定**
  （无重定位解释），必须保留在门禁中，两者不得一起放开。

### 提交与失败语义

- 装载必须在首次可运行状态提交前完成全部校验、映射、bootstrap block与initial authority。
  失败回滚未提交状态或进入全局fail-stop，不向其他执行主体发布partial authority/effect，不留下可运行partial root。
- initial authority 必须在目标首次可执行**之前**安装完毕；安装失败不得 start。
- 任何失败都不降级解释、不猜测、不部分映射。
- 从 bundle 取出 root 时，内核侧的 stack/bootstrap/rsp 保留区间必须参与校验。
- 若 RW 段 `[p_filesz, p_memsz)` 尾部依赖"页已清零"这一实现事实（当前经 `memory_object_commit` 成立），
  该依赖必须显式记录，或改为装载器义务。

### 范围边界

- 该装载器只解决"一张完整映像如何加载"。`user/`镜像内被`*_child_start`/`*_end`符号夹出、当前由`native_image`
  描述的**字节区间**不属于它的职责；那些区间的独立化属于`DEV-007`的member迁移，`native_image`随该迁移一并退休，
  不因为引入装载器而获得保留理由，也不在退休前投资维护。
- Kernel只启动唯一root；其余成员由root通过普通平台原语启动，不存在Kernel成员准入或专用签发链。
- 落地顺序是先纯逻辑与host单测、再接入启动路径；接入前必须存在一条在替换前为红的证人（见`current_todo.md`的
  `DEV-007`关闭动作）。

### 既有实现复审记录（仅追溯，不建立当前职责）

本节由两个未参与设计的fresh context按互补角度复审（契约vs真实代码与完备性；信任边界与authority归属），
结论已并入上文。其中最重要的一条修订：entry/layout的authority来源由"映像自述取代常量"**改判为**
"外层固定绑定 + Kernel只做符合性验证" —— 原写法与本文`## 确认边界`、`## 启动信任链`两条`CONFIRMED`条款直接冲突。
其余已并入：program header表与文件边界、`PN_XNUM`、`e_ident`与字节序、`p_align`语义、`p_flags`保留位、
保留区间（stack/bootstrap/rsp）、事务提交与回滚、authority先于首次取指、失败终止类别待裁定、
"section header出现即拒绝"改为忽略、`.relocations==0`的归因与`.data/.bss`分开。
仍未裁定：bound的具体数值、装载失败的终止类别、`EI_OSABI`是否必须为System V。

### 当前裁定

- Kernel按有界启动描述映射root，不规定binfmt、不认证bundle。描述生产者承担格式解释，Kernel承担映射与authority安全。
- **root 的字节来源取"从bundle取"**：root 不再嵌在内核镜像内。
  这使root source与Kernel分离，是解决`DEV-007`的identity隔离问题的必要步骤
  （改一个userspace模块不再改变Kernel artifact的字节）。
  交付复用EFI有界读取transport；读取与seal不证明认证。Locator、索引与ownership由R5a冻结。
- 布局事实随外置索引交付，不编进Kernel；同一Kernel必须能运行布局不同的合法root。

## Bundle内容与成员独立化候选契约

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

职责边界已由KARCH-012确认；本节的容器、定位与字段级编码仍待R5a冻结，不因职责确认而自动确认wire。
R5a的可复审字段候选见`../implementation/root-bundle-index.md`；locator、预算、source lifetime与bootstrap数据交付均未自动确认。

### Bundle的最小内容（内核侧唯一的内容要求）

- Bundle必须至少含两样：**一份基本索引**与**init可执行映像**。索引只需携带"启动init"所需的那几个事实
  （字节范围/目标地址与大小/保护/entry/保留区间，见`## Root镜像装载器候选契约`的提交与失败语义）；
  多一个字段都不要求，也不做任何成员、依赖或policy解释。
- 索引之外的一切内容Kernel不读、不验证、不解释 —— 它们在init启动之后由init自己解释。
- init的格式不由Kernel规定（见`### 符合性验证的边界`）：Kernel只知道"把这段字节映射到那里、然后从这里跳"。
- 索引位于不可变bundle中，不要求认证；Kernel按不可信输入校验，seal不得被解释为认证。

### Bundle索引的候选形状（R5 的契约面）

R5 的内核侧工作只有两件：去掉 `src/arch/x86_64/bin/container.S` 的 `.incbin`（init 不再嵌进 Kernel artifact），
以及**把索引定下来** —— "按什么映射 init"这份事实从此由索引提供，而不是构建期内核常量。

- **内容**：启动 init 所需的那几个事实（它描述的那段字节在 bundle 内的位置与长度、目标虚拟地址与大小、保护、
  entry、保留区间）。初始authority候选沿用当前Kernel真实bootstrap机制，不提供通用plan wire。**不含任何成员、依赖、role、policy 字段。**
- **位置语义**：索引必须落在不可变bundle内。定位必须唯一、有界；Kernel不遍历ustar目录，locator交付由R5a冻结。
- **编码**：沿用本项目既有的wire风格（显式小端、逐字段有界读取、每个上界有显式数值与唯一owner），
  **不发明第三种格式**（已有：ELF映像、ustar容器、experimental wire家族）。字段级schema的实现owner在落地时
  建在`../implementation/`下，与`elf-image-loading.md`同级；本节只固定要求本身。
- **拒绝语义**：索引缺失、越界、字段非法、与本次交付source及bundle范围不符时一律fail closed；
  **不得回退到内核内置值**（那是把成员内容塞回Kernel closure的老路），也不得猜测或部分映射。
- **与启动路径的关系**：索引提供root映射描述；Kernel不解析ELF或include root派生布局，格式判据归描述生产者。
- **可验证要求与证人**：门禁是"改一个成员源文件不改变Kernel artifact identity"的repository反例；它在替换前
  **为红**（已实测：改debug成员一条`nop`，`zero.efi`的hash随之改变），完成后必须不再发生。
- **仍未裁定**：索引是否需要携带"它所描述那段字节的内容身份"（hash/测量值，Kernel当前无hash原语）；
  索引自身自洽性的校验深度；bound的具体数值（段数、单个映像上限）。

### 成员映像的形态

- Kernel不规定成员格式、数量或组织。Zero自有init的成员产物与服务组合是userspace实现选择，不是第三方bundle准入要求。
- 当前child独立产物仍被链接进root；产物独立化不等于Kernel closure隔离。真实状态与证人见R3/R5。
- `native_image`仍有真实消费者；R4须先迁移全部消费者再删除旧parser与登记，不保留wrapper。

### 绑定事实的authority来源

- Root启动描述由打包方生产、随外置索引交付，Kernel独立校验安全。
- 后续启动由实际持有construction、memory与capability权限的userspace发起，不要求另建签发链。

### 符合性验证的边界

- Kernel独立强制映射安全、实际source extent、ownership和authority边界；格式解释归打包方或userspace loader。
- 是否验证成员内容和签名由root自定。验证意见不能替代Kernel的capability、mapping、IRQ/DMA及effect校验。

### 成员与mode的分离

- Production与userspace test使用**同一**envelope、transport与root启动路径；
  共同格式不表示共同authority、成员或artifact identity（本文`## Root Bundle边界`，`CONFIRMED`）。
  不得为测试建立Kernel侧test-only启动入口或embedded fallback。
- 成员分类（**更正**）：`production_registry_child`是production成员；两个`ZERO_PRODUCTION_DEVICE_ACCEPTANCE`下的device child
  是验收成员；而`production_debug_child`**当前没有任何launcher**（全树只命中它自身的定义，对比`production_registry_child`
  被`user/init/reference_root.c`使用），且它断言的是**production安全不变量**（`DEBUG_WRITE`在production下只对内核bootstrap
  创建的init开放，普通child必须被拒，见`../learning/interrupt-and-syscall.md`）。其分类待其成员化后确定，不得仅当测试成员处理。

### 可验证要求

- 每个成员必须有**独立content identity**，"改一个成员源文件"只改变该成员产物的identity。
- Content identity由打包器与证据消费方拥有，不是Kernel认证前提；source extent与不可变性仍必须独立验证。
- 两次启动的runtime identity不能由相同content identity代替。
- production member与acceptance/test member必须各自拥有可区分的artifact/candidate identity，且需要一个gate断言
  "改acceptance成员不改变production成员的identity"。
- Root启动提交与失败边界服从KARCH-012；后续成员使用各public ABI已有的事务边界，不预建全新launch协议。
- **关闭`DEV-007`的那条门禁只能在payload移出Kernel artifact之后成立**：只要成员字节仍以`.incbin`形式进入Kernel artifact，
  改成员内容就仍会改变Kernel artifact identity。因此本节的产物独立化**不等于**关闭`DEV-007`；交付路径（bundle transport）
  必须在移除`.incbin`之前完成。顺序与证人见`../status/current_todo.md`。

### 仍待冻结

- Locator与字段级索引编码、source lifetime、段数/字节/页预算、初始上下文与authority请求的精确边界。
- 装载失败的typed终止类别，以及回滚或全局fail-stop的实现边界。
- 是否保留打包器侧摘要作证据绑定；摘要不是认证前提，不能替代source与不可变性检查。

## 内核终结语义与关机边界候选契约

状态：`CONFIRMED`；报告字段、容量与提交协议仍由observability候选另行冻结。

要解决的问题：内核拉起 root 之后，自己的使命是什么、在什么时候结束。今天这一点由隐式假设决定 ——
`src/kernel/production_init.c` 把 root 进程的存活当成自己的前提，root 一退出就 `panic`
（`panic: production init exited: status=...`），即把"平台没有东西可跑了"当成故障。

### Kernel的使命在root退出时结束

- Kernel的职责是**提供平台运行被指定的root**，不是维持一个系统。root退出（正常退出或被终止）后，
  Kernel没有"应该"存在的东西可跑：不重启root、不寻找替代、不重建调度、不留一个空转的平台。
- 因此root退出导致的是**终结**（terminal state），不是"启动失败"。区别不在机制 —— 停止路径、唯一terminal owner、
  串口封口、dump与信封仍由`./observability.md`的`## Terminal Dump`与`## Termination Report`唯一拥有，本节不复制 ——
  而在**语义分类**：boot失败是故障（继续按本文`## 启动信任链`的有界`safe stop`/system terminal state条款处理），
  root退出是使命完成。terminal seizure不可撤销、不恢复调度或用户态这两条约束继续适用。
- 今天的行为是"不等待"：root一退出立即终结。子树是否有序结束见下文"已裁定"。
- **触发点与动作（2026-10-01 维护者裁定）**：
  - **触发**：root的**main thread终止**。正常退出、从entry返回、致命错误、显式`process_exit`都算同一个事件；
    实际进入EXITED才触发；当前没有独立entry-return producer，不能由入口名字造normal/0。root不需要配合，也不依赖它调用某个退出syscall —— 这正是"root写得好赖不影响内核"的落点。
  - **动作（最新维护者认可的有界停止语义）**：actual main EXITED后，本地IF=0直接fail-stop，复用现NMI IPI有界attempt stop，
    唯一terminal owner有界尝试最小事实报告后本地halt；其他fatal已占owner时不发第二信封，报告可能缺失。
    传播期间允许远端继续操作，不加admission封口，不等待普通cleanup、逐线程EXITED或reap。
  - **各级后代不需要级联机制**：不走thread/process tree；stop不足时远端及后代可能继续执行，
    不以“终结”声称瞬间全部停止。全机停止声明须独立证明availability、delivery、ACK与started CPU coverage。
  - **started CPU coverage 的强度（2026-12-05 定稿）**：只对**我们尝试启动的那批 CPU**负责——
    `proven` 表示启动循环跑完且每个非 BSP CPU 要么已 `CPU_DIAG_READY`、要么被显式记为不可用跳过；
    不声称覆盖硬件全集（MADT 漏报、热插拔、离线 CPU 不在内）。dump 同时给出 `started` 与
    `skipped_unusable` 计数，供核对这个集合。启动循环没跑完（例如中途 panic）时仍是 `unknown`。
  - **纪律**：这个动作**不能**被当作"effect已回收"的证明（`./architecture/root-bundle-and-kernel-closure.md`的
    Fail Closed明写不得用process死亡、timeout或日志替代containment证明）。逐个进程的terminate/revoke/资源回收是
    root活着时的职责，终态路径上不做。
- **main thread与线程级语义（2026-10-01 同裁定）**：
  - **main thread的身份取"Kernel创建的那个线程"**：它就是选择该target时Kernel为它创建的第一个线程。不需要外层
    launch description另行指定，也不新增外层契约。
  - **非main线程的退出不影响整个进程**：任何非main线程退出（无论何种方式）只结束它自己，root进程继续。
    这是POSIX式普通语义，而且**今天的实现已经如此** —— `process_begin_exit_info`的调用点只有三处
    （构造中止、`PROCESS_TERMINATE`目标、`PROCESS_EXIT`），线程退出路径完全不碰进程退出；进程只在
    `thread_count == 0`时finalize。
  - **例外与交界**：`process_exit`是"我决定结束这个进程"的显式动作，任意线程都可调用；它必然连main thread一起终止，
    因此也就终结世界。这与上一条不矛盾：按身份区分的是**main thread自身退出**这个事件，不是"谁有资格调用结束动作"。
  不要求typed `launch authorization`/`launch fact`。今天"谁能启动进程"由resource-domain right表达
    （`ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS`/`_CREATE_CHILD`，
    见`include/zero/experimental/construction.h`），而capability可duplicate/transfer —— 但被转交这类能力的对象
    **不能**触发或阻止本节规定的终结：终结只绑main thread。

### Kernel不对root的退出做成功/失败判断

- Kernel提交的是**事实**：哪个process、exit status，以及root自述的终止报告（writer/reader、提交点、冻结与披露边界
  见`./observability.md`的`## Termination Report`）。Kernel不解释报告内容，也不据它改变terminal reason、
  envelope分类或停止语义。
- "这一次启动算不算成功"由消费方判定（host parser、外层policy），不由Kernel —— 与`## Termination Report`同一条理由：
  `assertion=pass`这类结论今天写在Kernel源码的字面量里，那条路径本来就要撤掉。
- 唯一terminal owner必须有界尝试输出一份事实信封，不允许重复提交；输出通道失败不能阻止最终停止。
  消费方缺少必要完整证据时只能判`INCOMPLETE/ERROR`，不能从"没看到failure"补造PASS。终态记录义务不等于保证通道送达。

### 关机不属于Kernel

- Kernel不提供关机、重启、断电或保存状态的入口与策略。这些是**平台级动作**，由持有相应资源的userspace服务发起。
- 零的形态：boot environment刻意在`boot_env_finalize()`后退出固件（本文`## 确认边界`，`CONFIRMED`），
  因此"操作固件"的可行形态是**ACPI电源管理块（PM1等）的MMIO/端口资源**，不是UEFI runtime service。
  Kernel在这件事里的角色只有**资源授权**（谁拿到了那段资源），没有"关机"这个syscall。
- 两件事必须分开：**Kernel终结**（main实际退出，平台使命结束，有界attempt stop后本地halt）与**关机**（用户态要断电，写ACPI寄存器）。
  前者是Kernel的事，后者是服务的事。Kernel终结不替关机负责：CPU停了不等于断电，在飞的DMA仍会继续写内存，
  所以只承诺claimant不再返回或提交普通状态；远端停止由独立stop事实限定，不承诺“内存不再变化”。
- 终态例外（2026-12-20维护者确认）：Kernel terminal owner接管COM1后，操作者可通过串口`ESC r`
  （`0x1b`后跟`r`或`R`）触发机器重启（8042/`0xcf9`/triple-fault兜底）。该命令只存在于不可返回的
  terminal路径，不进入正常syscall/ABI或资源授权路径，也不提供关机/断电。

### 仍未裁定

本节生命周期方向与上述有界attempt stop策略已裁定；binding冻结接线和精确terminal编码仍属下层候选，不因方向确认而冻结。
不再保留专用`launch authorization`载体或wire待裁项。
下一片仅文档准备：绑定/start commit与main一次性交接候选由`../implementation/concurrency.md`的
`## Root main-thread终态最小切片候选`拥有；中性最小事实与stop结果的独立schema候选由
`../implementation/silent-boot-diagnostics.md`的`## Root终态最小事实schema候选`拥有。二者均PROPOSED、未实现、未实测，
不重问main-thread生命周期方向，不以有界stop返回声称全机冻结，不提前实现Termination Report buffer。

## Early Page-Table Entry Import候选契约

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`

当前`paging_entry_phys_addr()`只验证地址部分，不能承担firmware page-table entry的完整安全导入。Pre-Pivot候选限定为四级分页
（`CR4.LA57=0`）、`EFER.NXE=1`、`MAXPHYADDR=32..52`，并按已验证的`PDPE1GB`能力接受1 GiB leaf。Machine probe还必须通过
architecture-specific CPUID/MSR证明page-table memory-encryption C-bit和key-ID语义未启用；无法证明时该boot environment不受支持：

- Walker跳过`P=0` entry，不解释其中software data；任一`P=1` entry超出Zero支持子集时整体失败。
- 以level-aware decoder替换`alignment + large_leaf`参数。Decoder按PML4/PUD/PMD/PTE及leaf/non-leaf唯一解释地址、`PS`、PAT位置和
  reserved mask；成功只返回physical base、leaf种类和cache selector。
- Present entry中的architecture reserved位一律拒绝，包括超`MAXPHYADDR`地址位、large-leaf alignment reserved位、PML4 bit 7、未验证
  `PDPE1GB`时的PUD `PS`及bits 59..62的unsupported protection-key语义。
- Bits 9..11作为firmware software-available位允许但丢弃；当前模式明确ignored的bits 52..58及non-leaf bit 6/8允许但丢弃，不继承其
  ownership或software identity。
- PTE bit 7是4 KiB PAT，2 MiB/1 GiB leaf bit 12是large PAT。Canonical helper按
  `selector = PWT | (PCD << 1) | (PAT << 2)`跨leaf size解码和重编码；early projection与runtime split共用该helper。
- Runtime `2 MiB -> 4 KiB`及`1 GiB -> 2 MiB -> 4 KiB`split发布后，全部child必须与原leaf保持continuous physical mapping、
  `RW/US/NX/A/D/G`及cache selector等价；新non-leaf不得继承原leaf `PWT/PCD/PAT`。
- 所有split allocation failure必须发生在publication前，保持原entry逐位不变、释放owned page且不产生部分TLB effect。1 GiB两阶段split
  必须在private pages中完整构造后一次发布。
- 多页`paging_direct_map_set_uc()`采用prepare/commit。Plan只保存physical range、expected raw entry/level/attributes及owned private pages；
  commit在paging serialization domain内从canonical root重新walk并精确revalidate后才首次发布。
- Pre-Pivot只允许higher-half direct map及可选bootstrap identity alias仍以cacheable方式到达目标range；发现其他cacheable alias时拒绝。
  每个alias path最多需要4个page-table page，总预算最多8页；overflow、allocation或revalidation失败产生零visible effect。
- 第一次page-table publish后不再执行可失败步骤。全部started CPU必须完成pre-change cache rendezvous、alias转换、TLB invalidation及ACK后才
  发布成功；无法证明hardware postcondition时只能fail-stop。
- EFI在projection前验证`IA32_PAT == X86_PAT_STANDARD`，切换CR3后kernel只复核、不重写。

确认前必须完成Intel/AMD公开架构依据复核及fresh-context审查。最低反例覆盖memory-encryption/key-ID未知、各level reserved/ignored/software
位、`MAXPHYADDR=48/52`、`PDPE1GB`缺失、`P=0`非零entry、selector 0..7全部leaf-size转换、全部split allocation failure、多页UC
allocation/revalidation/alias/cache/TLB failure、容量512/513及membership coalescing。Host seam只能调用production decoder/selector/split逻辑。

## Future Raw Framebuffer交接

状态：`PROPOSED`

- Boot framebuffer可以作为optional provider-neutral artifact交接，为无显卡driver时的fallback输出提供linear scanout surface；它不预先固定
  display manager、driver binding或正式display provider对象模型。
- Artifact只包含exact physical byte extent、width/height、pitch、pixel format/channel mask和cache preference；不得包含PCI identity、BAR
  index、connector、EDID、mode-setting authority、runtime owner或firmware protocol pointer。
- Exact byte extent与page-aligned mapping/protection extent必须分开记录，并验证全部乘加、pitch、mask、physical range及cache alias。
- Runtime consumer必须通过normal physical-resource和mapping authority保护extent与cache class；framebuffer不是普通RAM，不进入buddy。
- 后续display driver只能通过已验证resource containment、generation、lease和cache compatibility接管；BAR包含关系或device path只能作为hint，
  不能证明ownership。
- 该候选不预留无producer enum，不进入x86/UEFI hard-required profile；首个fallback consumer与首个接管driver共同证明最小ABI后再实施。

## 启动信任链

状态：`CONFIRMED`

- 启动者指定唯一bundle，Kernel在本次boot创建唯一root及初始authority根；不要求外层认证或固定首验证器。
- 启动索引描述root的字节范围、映射和初始上下文；Kernel独立校验安全，不把输入自述当作权限或硬件安全证明。
- `boot_env_finalize()`后的firmware exit、final memory map、ownership和query closure不可回退；失败只能有界safe stop或进入
  system terminal state，不等待未建立的恢复授权。
- Command line或bundle选择不能扩大Kernel可授予的资源、诊断披露或绕过硬件隔离；不因缺失认证而要求额外验证器。

## 固件服务边界

状态：`CONFIRMED`

- Boot environment不运行完整ACPI/DT provider，不拥有device graph或driver。
- `firmware_service`以新provider source/incarnation解释完整namespace、method、Notify/GPE及dynamic relation；native pointer/handle只存在于
  provider-private attachment。
- 已复制并由kernel接纳的immutable facts可在provider death后保留；依赖在线method的operation立即stale。Provider replacement不等于
  physical remove，只有存在/resource/security fact变化或online dependency是claim prerequisite时才撤销受影响claim。
