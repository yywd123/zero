# KARCH-012 Root Bundle与Kernel Production Closure
状态：`CONFIRMED`
上次语义基线：`b5ced33bca8e`

本文是Root Bundle与Kernel production closure的唯一精确高层owner。
本文只规定职责、信任边界、identity、authority、launch提交和失败语义，不复制KARCH-007的完整启动模型。

## 术语与范围

**Kernel production closure**是形成Kernel artifact语义的Kernel-owned source、configuration、tool input与派生产物闭包。
闭包边界由事实所有权和对最终Kernel artifact语义的影响决定，不由仓库路径、构建目录或发布包装决定。
本文不枚举具体translation unit、生成步骤、工具文件、链接成员或artifact布局。

**外部component**是Kernel production closure之外的普通userspace、service、driver、provider、test dispatcher和第三方component。
外部component可以与Kernel同仓、共同发布或共享工程设施，但不因此进入Kernel trust closure。

**Root Bundle**是向启动链交付的sealed opaque candidate transport。
它可以承载待验证component和数据，但不是authority、policy owner、member权限表或可信执行决定。

**首验证器**是由外层authenticated root policy固定的第一个userspace verifier。
它解释Root Bundle中的rich package policy、member policy和test policy，并请求后续受约束launch。

**Verified launch mechanism**是Kernel验证并原子提交目标执行和初始authority的small、typed、bounded机制。
它不解释package依赖、service policy、test含义或business result。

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

Root Bundle只提供sealed opaque candidate及其有界transport，不提供可信member解释。
Bundle内名称、路径、顺序、role、标签或自述权限不能选择首验证器、启动mode或initial authority。
Root Bundle也不能声明自己已经通过验证，不能把其内容identity提升为runtime authority。

Candidate在首验证器完成验证前不得被当作可信可执行member或可信policy来源。
Seal只证明candidate在适用边界内保持所验证的不变性，不证明其内容安全、适用或有权执行。
Transport成功只证明candidate被交付，不证明任何member被接受、launch提交或service可用。

Root Bundle format identity、candidate content identity和其中component identity必须可区分。

## 外层Root Policy与首验证器

外层authenticated root policy固定本次启动的mode、首验证器identity和candidate applicability。
Root Bundle不能自选verifier、覆盖mode、扩大applicability或为member授予authority。
首验证器的执行资格来自外层root policy建立的受约束启动事实，不来自bundle membership。

首验证器位于userspace，拥有解释rich package policy、member选择、依赖关系和test policy的职责。
Kernel不解析这些rich policy，也不按component名称或role决定谁应启动。
Kernel只接受并验证由适用policy链导出的small、typed、bounded launch fact或authorization。

Launch fact必须绑定当前boot与mode、精确verifier、精确target、已验证source、执行映像和initial authority plan。
这些绑定必须足以拒绝跨boot、跨mode、跨verifier、跨candidate或跨target复用。
无法证明launch fact适用于当前runtime identity时，Kernel必须拒绝launch。

`init`、manager、service、driver、provider和test dispatcher都是首验证器后的普通userspace member。
它们不因名称、启动顺序、PID、package role、production用途或test用途获得隐式权限。
每个member只能取得为其精确target与职责显式安装的initial authority。

## Production与Test统一边界

Production与test共用Root Bundle envelope、candidate transport、首验证器路径和verified launch mechanism。
共同机制确保两种mode经过相同信任边界和Kernel launch提交规则，而不是建立test-only Kernel启动入口。

共同机制不表示共同authority。
Production与test的mode、authenticated root policy、适用member、initial authority、semantic result和terminal policy必须分别绑定。
Test member不能因使用共同envelope进入production，production member也不能继承test policy或test authority。

Mode必须由外层authenticated root policy确定，不能由bundle内容、host选择、member名称或运行中请求改写。
首验证器只能接受适用于当前mode的member和authority plan。
Kernel只验证mode-bound launch fact，不解释production或test的业务含义。

Test dispatcher是普通userspace member，只持有test root policy明确授予且经过衰减的authority。
它不能注册Kernel内部控制入口、替换production算法、读取Kernel private state或绕过production isolation。

## Verified Launch

Launch必须在目标开始执行前原子安装exact、bounded initial authority plan并提交精确target。
Initial plan必须绑定target identity与incarnation，并枚举允许安装的capability、范围、rights和必要资源作用。
名称、role、同owner关系或“system component”标签都不能替代plan中的显式authority。

Kernel必须在唯一launch commit验证target仍处于未执行状态、authorization仍有效、source authority仍可用，
并验证全部initial authority均由当前root policy domain通过exact initial plan完整授权、枚举并按允许关系单调衰减。
Initial plan不能建立第二root或plan外authority；任何未枚举authority、ambient privilege、额外effect或并发target mutation都必须使launch失败。

Launch成功时，initial authority安装与target首次可执行状态在同一提交边界生效。
Launch失败时不得留下partial thread、partial authority、partial mapping、partial effect或可被后续误认为已启动的target状态。
结果未知时不得盲目重放launch；target与相关authority必须保持不可混淆且fail closed。

Launch commit只证明精确target已按精确plan开始执行。
它不证明component完成初始化，不证明service `READY`，不证明business operation成功，也不证明system terminal。
后续readiness、业务结果和生命周期终态由各自canonical owner独立提交。

Initial capability不得包含ambient `CAP_ALL`、按名称取得的特权或可任意安装authority的manager后门。

## Authority、Effect与死亡语义

共同Root Bundle或transport不得合并、转换或扩大launch、component、service、test或effect authority。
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

无法证明candidate seal、mode applicability、首验证器identity、target identity或launch authorization时，不得启动target。
无法证明initial authority plan完整、有界且只包含允许authority时，不得安装其任何部分。
无法证明launch是否提交时，不得创建可能重复执行或重复建立effect的新target。

无法证明外部component变化不会反向影响Kernel closure时，不得把所得Kernel artifact视为有效production artifact。
无法证明production与test result authority分离时，不得从共同transport产生语义结果。
无法证明effect已经contained或资源可以安全复用时，必须保持隔离，不得用process死亡、timeout或日志替代证明。

容量不足、identity耗尽、验证输入不完整或canonical owner不可用时，相关domain必须拒绝新作用或保持不可用。
Fail closed不得扩大Kernel职责、恢复embedded userspace policy或建立test-only特权路径。

## 重评条件

只有真实平台无法在不让Kernel解释rich package policy的前提下固定首验证器时，才重评首验证器边界。
只有不可绕过安全机制无法通过public Kernel ABI和bounded launch fact供userspace安全使用时，才重评Kernel closure职责。
只有production与test无法在共同机制上保持mode、authority和result identity隔离时，才重评统一Root Bundle模型。
只有真实runtime需求无法用atomic initial authority安装和独立effect settlement形成安全后置条件时，才重评launch模型。
只有现有identity分离无法阻止外部component反向影响Kernel semantics或产生组合歧义时，才重评closure identity边界。
构建便利、同仓开发、减少userspace步骤、测试注入便利或统一发布名称都不是扩大Kernel closure或Root Bundle authority的理由。
