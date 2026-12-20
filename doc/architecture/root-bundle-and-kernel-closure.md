# KARCH-012 Root Bundle与Kernel Production Closure
状态：`CONFIRMED`
上次语义基线：`a00d532`

本文是Root Bundle与Kernel production closure的唯一精确高层owner。
本文只规定职责、信任边界、identity、authority、launch提交和失败语义，不复制KARCH-007的完整启动模型。

## 术语与范围

**Kernel production closure**是形成Kernel artifact语义的Kernel-owned source、configuration、tool input与派生产物闭包。
闭包边界由事实所有权和对最终Kernel artifact语义的影响决定，不由仓库路径、构建目录或发布包装决定。
本文不枚举具体translation unit、生成步骤、工具文件、链接成员或artifact布局。

**外部component**是Kernel production closure之外的普通userspace、service、driver、provider、test dispatcher和第三方component。
外部component可以与Kernel同仓、共同发布或共享工程设施，但不因此进入Kernel trust closure。

**Root Bundle**是启动者为本次启动指定的有界输入，至少包含基本启动索引和root可执行映像。
它可以承载其他component和数据，但不因内容自述成为authority或policy owner。

**Root**是Kernel从指定bundle拉起的唯一初始userspace process，本文也称`init`。它不必承担验证器职责；
其余内容、成员格式、依赖、签名验证和服务选择均由它自行处理。

**Root启动交接**是Kernel验证有界启动描述、建立精确process/thread及初始authority、随后提交首次执行的机制。
它不是包认证或后续component专用的verified launch authorization协议。

## Kernel Production Closure

Kernel production closure只包含形成Kernel artifact语义所必需且由Kernel责任域拥有的输入与产物。
Kernel source、configuration和tool input只有在其变化可能改变Kernel-owned artifact semantics时才属于该closure。
Kernel artifact semantics包括Kernel执行语义、安全边界、公开Kernel ABI行为和Kernel-owned identity所覆盖的内容。

普通userspace、service、driver、provider、test dispatcher、fixture和第三方component不属于Kernel production closure。
它们的内容、存在性、顺序、选择结果或package policy不得成为Kernel closure的输入。
它们也不得通过生成配置、选择代码、改变工具行为或其他反向通道影响Kernel artifact semantics。

同仓不等于同一trust closure，共同构建不等于共同authority，共同发布也不等于共同artifact identity。
Kernel与外部component之间的依赖方向必须是外部component消费明确public Kernel ABI。
Kernel不得反向理解service protocol、driver内部契约、test dispatcher语义、第三方runtime或package-private状态。

外部component内容变化可以改变Root Bundle identity、runtime System identity或distribution identity。
同一变化不得选择或改变Kernel-owned closure，也不得改变对应Kernel artifact semantics。
无法证明外部变化与Kernel closure隔离时，Kernel artifact不得被视为由有效production closure形成。

Kernel production closure不是全仓source closure、完整system closure或distribution closure。

## Root Bundle边界

任何人可以为同一Kernel自行打包bundle。Kernel不要求bundle经过签名、外层认证、首验证器或member准入验证；
选择本次启动的bundle是启动输入选择，不是对其善意、完整系统功能或安全软件供应链的证明。

Kernel只读取启动root所需的small、typed、bounded基本信息，并映射该输入中被明确描述的root字节。
Kernel不枚举、验证或启动其余成员，不解释依赖、role、test plan、member policy或服务拓扑。
索引和映像均按不可信数据处理；长度、算术、范围、保护、entry、保留区间和资源预算必须独立验证。

Seal只证明适用边界内的不可变性，不证明认证、安全或执行许可。Transport成功只证明输入已交付，
不证明root已启动、member被接受或service可用。映射时必须使用已校验且不能被并发替换的同一source与extent。
Root Bundle format identity、bundle content identity和其中component identity必须可区分。

## Root与authority边界

Kernel为本次boot建立唯一初始authority根，并把明确可授予且经过验证的有界authority安装给root。
Root identity由实际创建的process/thread及本次boot绑定，不由`init`名称、PID、路径或bundle自述代替。
Bundle启动描述可以请求初始authority，但不能铸造capability、突破启动时可授予的资源上限或省略hardware安全前置条件。

Root自行决定是否验证其他component，以及如何创建、装载、授权和启动它们。后续操作使用普通public Kernel ABI，
受现有capability、construction、mapping、quota、IRQ/DMA及effect生命周期约束；不要求另建首验证器或专用签发链。
组件名称、production/test用途、同bundle或同owner关系都不产生额外权限。

## Production与Test统一边界

Production与userspace test共用Root Bundle envelope、transport和root启动机制，不建立test-only Kernel启动入口。
不同bundle可运行不同的root与成员；Kernel不按member role拒绝测试程序，也不解释production/test业务含义。
包适用性和成员选择属于root或外部消费方，不构成强制认证链。

共同机制不表示共同authority或共同结果。任何Kernel可识别的执行/诊断配置都必须保持明确来源与有界权限，
不得通过bundle标签、test名称或运行时flag关闭基础隔离、扩大披露或建立测试特权旁路。
Test dispatcher是只持有显式capability的普通userspace程序，不能替换Kernel算法或取得Kernel内部控制入口。

## Root启动提交

Root首次执行前必须完成启动描述校验、映射、初始上下文及完整有界authority安装。
首次可运行状态是交接提交边界；提交前不得发布可运行thread或对其他执行主体可用的partial authority/effect。
失败必须回滚未提交状态，或进入明确全局fail-stop终态；不得启动部分root、回退embedded映像或重试建立第二authority根。
无法证明是否提交时不得盲目重放。Initial capability不得包含ambient `CAP_ALL`、按名称取得的特权或安装authority的后门。

启动提交只证明精确root已开始执行，不证明其善意、初始化完成、service `READY`或业务成功。
后续readiness、业务结果和生命周期终态分别由实际producer与对应canonical owner提交。

## Root结束与Kernel终结

Root的main thread是Kernel在该次启动中为root创建的初始线程，其终结资格不随capability转交。
Main thread实际进入EXITED后，claimant保持本地IF=0直接进入fail-stop；唯一terminal owner复用现NMI IPI有界尝试停止远端CPU，
有界尝试最小事实输出后本地halt、不再返回用户态。停止传播期间允许远端继续操作，不增加admission封口。
不要求逐线程EXITED、普通cleanup或reap；不保证所有CPU响应，只有availability、delivery、ACK与started coverage证明充分时才能声明全机停止。
非main线程单独退出不触发全局终结；显式process退出或终止若结束main thread，同样触发该终态。
Kernel不等待后代级联回收，不重启root、不寻找替代程序，也不保留空转系统。

Kernel输出root终止事实及有界终止报告，不判断root退出是否意味着业务成功。Root自述内容是evidence，不是authority；
未提交、损坏或缺失的自述不能被补造成PASS。报告内容与编码由observability契约拥有，不在本层预建格式。
输出必须有界，输出通道失败不能阻止最终停止；消费方未取得完整必要证据时不能声称完成。

Kernel终结不是关机。关机由持有相应硬件资源的userspace发起；停CPU不证明DMA停止、effect已回收、内存不再变化或已经断电。

## Authority、Effect与死亡语义

共同Root Bundle或transport不得合并、转换或扩大component、service、test或effect authority。
Capability与effect的关系服从KARCH-003，process死亡与关联关系结算服从KARCH-005，terminal及其evidence服从KARCH-010；
KARCH-012只要求bundle membership、member名称、启动顺序和共同transport都不能旁路这些owner与binding。

## Result与evidence边界

Production与test共用bundle或transport时，semantic result仍由对应mode、source和target的canonical owner产生。
Diagnostic或observer evidence不能因共同bundle、共同transport或时间关联替代semantic result，也不能扩大任何member authority；
result、diagnostic evidence、terminal transport和external observation的分离及失败语义统一服从KARCH-010。

## Identity分离

Kernel Closure identity、Root Bundle identity、runtime System identity和distribution identity是独立identity。
每个identity只覆盖其canonical owner负责的事实和内容，不能从另一个identity的存在、相等或成功验证中推导。

Root Bundle不拥有Kernel identity，whole-system聚合也不拥有或重定义Kernel identity。
它们只能引用精确Kernel artifact及其独立identity，不能把外部component变化吸收到Kernel identity中。

Kernel identity不证明Root Bundle适用，不证明runtime System成功启动，也不证明distribution满足其独立责任。
Root Bundle identity不证明任何member获得authority，runtime System identity也不证明business success或hardware observation。

Identity组合必须保持type、source、incarnation和适用范围不可歧义。
缺失identity、identity错配、source不明或跨mode复用时，相关launch、组合或发布判断必须fail closed。

## 工程与分发层次

Build与release如何证明closure、artifact provenance、platform observation和许可证责任，属于engineering、验证与distribution文档。
这些层次可以提供证据，但不能重新定义KARCH-012的closure owner、Root Bundle authority边界、launch语义或identity分离。
KARCH-012不规定具体工具、记录编码、构建拓扑、验证流程或分发材料。

## Fail Closed

无法证明启动source不可变、范围与ownership、target identity、映射安全或初始authority预算时，不得启动root。

本条的“不可变”与KARCH-007 §7的`immutability`同义，按写入者类别与提交点分解，不表示“从未被写过”，
并按KARCH-015的生效机制与信任归类分支：

- **隔离模式**（KARCH-015隔离模式启用条件满足，硬件隔离机制已生效）：每一类可到达该source的不受信写入者，都必须有由
  已存在机制完成的提交点：受管映射上的CPU写由`seal(NO_WRITE)`消除；设备DMA由`GCMD.TE`的disabled→enabled转换完成消除，
  其排空与环境前提见`doc/implementation/root-bundle-index.md:112-118`（Intel VT-d Rev.5.0 §6.5.4；全部相关DMA经已覆盖DRHD；
  deny-all tables有效；无AT=10b、ATS或绕过DMA）。仅`GSTS.TES=1` readback、单独WBF或无DR/DW的IOTLB命令不得替代该转换。
  平台不具备某类机制时不进入本分支。
- **未隔离模式（`TRUSTED_UNISOLATED`）**：设备DMA属于KARCH-015 §2的受信TCB路径；其driver由root/userspace策略显式授权，
  设备组按KARCH-015归类，该DMA路径的authority归属必须显式登记；不表述为“不可写”，也不要求用隔离机制提交点证明source
  对所有写入者不可变。未被显式归入该TCB路径的写入者仍须按可用的已存在机制逐一消除。
- 提交点不得晚于该source的首次映射与首次读取；仅声明一个时刻不构成该事实。
- 必须逐项列出全部可到达类别，并区分不受信写入者、按KARCH-015显式登记的TCB DMA路径与TCB自身持有的路径：
  不受信写入者必须全部消除（未隔离模式下经显式登记归入TCB路径的设备DMA除外），仍有可达写入者时本条不成立；
  TCB自身持有的路径（内核直连映射与内核自建alias，以及未隔离模式下显式登记的受信设备DMA）必须显式列出其authority归属，
  不因本条被消除，且不得被表述为“不可写”。
- 提交点之前的窗口不因任何声明而成为可信来源；在途translated请求（AT=10b）、peer destinations、TE前对table backing的篡改，
  以及上述环境前提之外的情形，均按未覆盖项登记于implementation层与`doc/status/current_todo.md`，
  不得据此推断窗口内未发生过写入。

不满足以上任一项时，不得据本条视为已证明不可变，因而不得启动root。
无法证明初始authority完整、有界且只包含允许authority时，不得交接给可执行target。
无法证明启动是否提交时，不得创建可能重复执行或重复建立effect的新target。

无法证明外部component变化不会反向影响Kernel closure时，不得把所得Kernel artifact视为有效production artifact。
无法证明production与test result authority分离时，不得从共同transport产生语义结果。
无法证明effect已经contained或资源可以安全复用时，必须保持隔离，不得用process死亡、timeout或日志替代证明。

容量不足、identity耗尽、验证输入不完整或canonical owner不可用时，相关domain必须拒绝新作用或保持不可用。
Fail closed不得扩大Kernel职责、恢复embedded userspace policy或建立test-only特权路径。

## 重评条件

只有真实平台无法通过有界启动描述建立root安全执行时，才重评启动边界。
只有不可绕过安全机制无法通过public Kernel ABI供userspace安全使用时，才重评Kernel closure职责。
只有production与test无法在共同机制上保持authority和result identity隔离时，才重评统一Root Bundle模型。
只有真实runtime需求无法用完整初始authority交接和独立effect settlement形成安全后置条件时，才重评启动模型。
只有现有identity分离无法阻止外部component反向影响Kernel semantics或产生组合歧义时，才重评closure identity边界。
构建便利、同仓开发、减少userspace步骤、测试注入便利或统一发布名称都不是扩大Kernel closure或Root Bundle authority的理由。
