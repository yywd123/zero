# Integration runtime payload交付链审计

状态：当前实现审计，不改变启动契约或authorities。推进顺序只由`doc/status/current_todo.md`中的`RT-*`条目维护。

## 要解决的矛盾

原`common.smoke`拆成独立case后，thread-control仍需要外置flat payload，Kernel仍解释测试manifest并启动内嵌
supervisor。删除旧case名称不是退役交付链；重新把thread-control嵌进Kernel也没有完成外置迁移。

本审计区分三个不同owner：测试输入及其选择、通用物理输入transport、私有回收观察。不能为了删除第一个owner的
旧入口，顺带删掉production Root Bundle transport，或用root main结束代替第三个owner。

## 当前真实路径

```text
ring3_smoke.nasm
  -> mk/kernel.mk: INTEGRATION_RUNTIME_PAYLOAD_BIN（排除Kernel嵌入）
  -> tools/scaffold/build.py取得Make输出路径
  -> debug.py / image_transaction.py生成test.mf并交付ring3.bin
  -> integration_runner.py复制私有ESP，核manifest与payload identity
  -> EFI读取test.mf与ring3.bin
  -> boot_env保存两份物理view / resource ledger
  -> x86_64/main.c调用integration_test_manifest_import_boot_payload
  -> common.thread_control_reclaim取得runtime payload
  -> common_arch.c启动内嵌ring3_smoke_supervisor，给它R-only payload mapping
  -> Ring 3 spawn_transaction创建真实child
  -> supervisor退出；Kernel consumer核DEAD / teardown，再drain页基线
```

关键源码锚点：

- `mk/kernel.mk:243`定义独立payload，`:247`排除其Kernel binary embedding。
- `tools/scaffold/debug.py:752`要求runtime-payload role，`:763`交付`ring3.bin`；
  `tools/scaffold/image_transaction.py:160`的manifest generator也要求同一role。
- `tools/scaffold/integration_runner.py:156`要求文件齐全，`:182`实际解析并核对payload摘要。
- `src/arch/x86_64/boot/efi/environment.c:649`的integration分支读取两份文件；
  `src/arch/x86_64/main.c:133`在运行case之前导入manifest。
- `src/integration/manifest.c:269`要求payload字段齐全，`:283`无条件取得runtime view。
  `payload_sha256`在此只校验词法，不重算内容摘要；host端摘要比较不是target端认证。
- `src/integration/tests/common.c:20`是runtime payload的case消费者。
- `src/integration/tests/common_arch.c:344`的supervisor机制另有DEBUG_WRITE和ownership消费者，
  不是只为runtime文件存在的无用wrapper。

## 可删除与不可连带删除的边界

`efi_capture_integration_runtime_payload`、固定测试payload identity及测试manifest业务字段属于旧测试交付链。
但当前不能直接删除：producer、host runner、EFI和Kernel manifest importer均要求它们，thread-control仍执行其字节。
Focused profile不选择thread-control也不例外：目前manifest导入早于catalog选择，host preparation同样没有按消费者省略文件。

以下通用机制仍有production消费者：

- `src/arch/x86_64/boot/efi/environment.c:658`把production bundle装入同一`runtime_payload`物理transport字段。
- `src/kernel/root_bundle_index/root_bundle_import.c:87`消费`boot_env_runtime_payload_view`及
  `BOOT_RESOURCE_RUNTIME_PAYLOAD`，核physical extent、resource identity和不可回收前提。
- `src/kernel/production_init.c:97`建立bundle的R-only mapping；公开bootstrap的`bundle_address`和
  `bundle_bytes`已在`:145`交付root。不能把字段名里的runtime当成旧smoke专用性证明。

Root已得到只读bundle字节；外置测试自身解释输入不需要重开已挂起的bounded memory-object提案。
但把supervisor变成root会改变观测与authority前提：root bootstrap使用返回的capability值，不能沿用固定handle
`0x100000001`；root main结束会触发终态，无法继续执行现有Kernel侧DEAD/drain断言。

## 已运行的审计证人

`python3 /tmp/zero-runtime-payload-audit.py`读取thread-control拆分的restored构建快照，重算真实payload字节摘要，
再通过现有`integration_manifest.write/parse`和`catalog.discover`检查各profile。
证据：`output/runtime-payload-transport-audit/evidence.json`，包含当前源码摘要、HEAD、dirty status及归档artifact绑定。

- 实际payload为994字节，摘要与restored BuildResult一致。
- 七个profile均接受合法输入，并拒绝缺失payload及同长度改一个字节的输入，错误为
  `runtime payload does not match manifest`。
- 只有`active`选择thread-control；其余六个profile仍要求payload。
- source catalog计数分别为：active 49、active-device-only 2、endpoint-only 2、wait-operation-only 2、
  phase6-waitset 5、phase6-call-completion 2、root-bootstrap-only 1。

这是host parser运行证据和源码依赖审计，不是七次QEMU执行、EFI缺文件实验或新的target回收验收。

## 后续切片的边界

`RT-002`已扩展既有外置`thread_lifecycle.c`，通过public ABI创建独立child process、8-slot domain、sealed RX code和RW stack，
使用真实返回handle和bootstrap domain，不沿用内嵌supervisor固定cap值。child从initial arguments取得栈底marker位置及值；
parent只读观察、acquire单次load、有界clock/yield，第二suspend token释放后才要求真实执行。正常路径撤观察mapping、
终止唯一线程，再核公开WAIT的`LAST_THREAD`、cookie和identity。失败先请求process终止，有限等待后报告原断言。

该实现先接住公开命题，不改manifest可选字段，也不删旧transport；它不提供原guest/domain组合覆盖、全部资源回收或硬件effect证明。
`root-thread-lifecycle`和`root-thread-lifecycle-smp2`使用相同业务oracle、仅改topology；profile的environment是整体替换，
须显式保留production mode、VT-d要求和fixture选择。正常/坏断言/还原及同Kernel证据见
`output/root-cross-process-thread-control/evidence.json`；raw精确条件复核不是另跑exact profile。fresh源码复审未发现可确认的新增缺陷，
范围见同目录`fresh-review.md`，未独立重跑或验收raw/hash。

私有supervisor DEAD、teardown和页基线已收拢到`common.c` consumer，但仍消费原guest/domain输入，不能因增加外置profile就删除。后续退役必须先接住这些命题，
以及DEBUG_WRITE/ownership共享supervisor消费者；本审计没有为它们新建生产观察ABI、callback或第二生命周期模型。

## 私有回收的实际观察对象

`common.c`的三个case共用`common_arch.c:344`的supervisor launcher，但仅thread-control从boot runtime view取得输入；
ownership和DEBUG_WRITE用各自嵌入guest。共有机制不等于三者都依赖`ring3.bin`，也不意味着迁出公共thread断言即可删launcher。

- launcher将已有supervisor `process_t` creator引用交付给`common.c:20`的`run_supervisor_reclaim`，不额外get。
  consumer在`:23–29`观察该supervisor的`PROCESS_DEAD`、`ADDRESS_SPACE_DEAD`、
  thread_count/active_refs归零、pgd/resource_account为空及mapping list为空；不是逐个检查它启动的child终态。
- `common.c:36`释放持有的supervisor检查引用后，`:48/57/66`分别以case开始时的buddy页数作有界drain目标。
  它是净页数观察，不单证每个child的terminal record、全部quota/ref来源或hardware effect。
- launcher创建root→supervisor→child三个domain，child cap额度32，supervisor额度额外包含其默认cap表；
  `:377`设置既有smoke factory授权，`:382–385`安装并要求固定domain handle。外置fixture的8-slot child domain、
  返回handle及无factory授权路径不是这些输入的等价替换。
- supervisor真实调用`spawn_transaction_run`与`supervisor_runtime`，包括payload装载、bootstrap、cap安装与cleanup；
  `user/integration/smoke_supervisor.c:114–118`的rollback cleanup可反复yield。新增fixture的有限失败等待没有验证这条旧路径。

`RT-003`已将私有观察与arch启动分开，仍需用替代输入接住“普通非root supervisor退出后的私有teardown/最后引用与case页基线”，或按治理明确处置其独有覆盖；
不能将观察对象换成root后等main退出再继续检查，因为root main退出会进入终态。此处只登记现有缺口，不新增join、观察ABI、
production callback或第二套生命周期，也不为删旧文件重新静态嵌入thread-control。执行顺序仍只在`current_todo.md`登记。

针对性运行证据为`output/runtime-supervisor-private-dead-witness/evidence.json`：仅当launcher输入指针等于真实boot runtime payload时，
临时将supervisor期望`PROCESS_DEAD`改为`PROCESS_DYING`，不改嵌入DEBUG_WRITE/ownership输入的比较。GCC Debug/TCG/SMP2下，
真实supervisor正常退出status0，但私有比较给dead0，case明确`thread_control_reclaim/-22`；31项后fail-fast，页92/92、无超时。
DEBUG_WRITE已先通过，ownership尚未运行，不按source顺序推断它通过。源码逐字还原后49项通过、页92/92。

这是Kernel integration断言变异，坏例Kernel随测试TU重建，不是同Kernel外置bundle替换。真实994字节payload摘要四跑不变；
首轮首跑/还原Kernel ELF与EFI大小相同但摘要不同，当时尚未定位；额外正常重运行与还原摘要相同，但没有实际CC证据，
因此该轮不称fresh重编译或Kernel字节复现。该证人只核DEAD判断敏感性，不单证其余teardown字段或完成观察机制迁移。

后续`output/runtime-source-order-fix/evidence.json`已定位并修复枚举顺序：旧ELF的150个DWARF CU集合相同，仅common/common_arch
两单元顺序交换；同一组object只交换这两个link成员，重现首跑ELF的完整摘要。实际Make强制重编单TU、重link后，
当前object/ELF/EFI逐字复现，排除了“本次单TU重编必然产生随机输出”的解释。根因是`find_files`直接消费未排序目录项。

`mk/kernel.mk`现在只在每个正向source group内排序，不改变选择条件或合并group；真实integration link的151个成员集合不变。
自动证人执行真实Make helper，仅替换最低层find输出，旧实现按z/a枚举时失败，修复后稳定输出a/z。
GCC Debug/TCG下再做同一DEAD负例及还原，正常/还原Kernel ELF、EFI和payload摘要全部相同；两拓扑及外置SMP2回归通过，
Python589项（24跳过）。此结论不覆盖Clang/Release、完整build工具闭包或私有观察机制迁移，旧归档保留首轮实际状态。

## 私有consumer分离切片

`integration_test_platform_start_supervised_smoke`仅保留原domain/factory/映射/线程启动路径，返回原先由launcher持有的creator引用。
`run_supervisor_reclaim`通过已有wait helper等待，然后逐字保留DEAD/teardown比较、诊断、最后put与错误返回；各case的页drain
仍在put之后。没有新增引用、第二套生命周期或生产观察ABI，三种真实输入也没有替换或重新嵌入runtime payload。

`output/supervisor-reclaim-consumer/evidence.json`比较搬移前后源码区间，除调用名称与wait wrapper外保持；三种输入各自的
DEAD→DYING负证均对应case/-22，页目标+1各自为case/-12，无外层超时且页92/92。正常/还原为SMP2 49项、SMP1 39项加10跳过，
页92/92和71/71，Python590项（24跳过）。正常/还原integration Kernel摘要相同，外置SMP2 Kernel与bundle摘要未因本片变化。
范围为GCC Debug/TCG/dirty树；fresh源码复审未发现新增引用缺陷，LOW文档finding已解决，见同证据目录`fresh-review.md`。
受审三份源码摘要与当前一致；复审未独立运行或验收raw/hash，也不覆盖后续remote_stop。这里只完成观察职责分离，旧交付链退役尚未完成。

## 最后线程终止的独立私有输入

既有`thread.remote_stop`现在以双suspend token执行真实production scheduler方法，消费第一token后仍SUSPENDED，重复消费为ESTALE，
最后resume后终止唯一线程。在原process creator引用仍持有时，核与supervisor consumer相同的DEAD、address-space teardown、
thread/active refs、pgd/resource_account和mapping list；最后put后再以原case buddy基线有界drain。

`output/remote-stop-private-reclaim/evidence.json`核GCC Debug/TCG/SMP2正常和还原49项、页92/92；DEAD→DYING为`remote_stop/-22`，
页目标+1为`remote_stop/-12`，两坏例39项后fail-fast，无外层超时。SMP1总体39项加10跳过、页71/71，remote_stop自身跳过，不作该case的
SMP1验收。Python591项（24跳过），正常/还原Kernel摘要相同，外置SMP2 Kernel/bundle摘要不变；本片未独立fresh复审。

这是普通非root process最后线程终止的私有输入，不替代外置public ABI/caller namespace/child用户指令进展，也不等同原
supervisor→payload→nested-child的domain/factory组合。公共thread控制已有RT-002，supervisor回收仍由ownership/debug/thread三个原输入承担；
该新增私有检查提供后续退役的一个替代消费者，但尚未据此删除runtime case或宣称组合覆盖已全部承接。

## 异常child的supervisor收尾输入

`common.supervisor_child_fault_reclaim`将已有UD2 guest作为payload交给原launcher。Kernel执行真实用户异常，Ring 3 supervisor通过
原WAIT/backend与runtime收尾后，以自己的正常PROCESS_EXIT报告异常child类别121；consumer核该正常退出类别、status及无自身fault信息，
并在creator引用仍持有时核完整DEAD/teardown，最后put后有界drain。121是`smoke_supervisor.c`中的用户态分类，不是Kernel errno。
原三个consumer与launcher均未改，此case不读取boot runtime payload，不以静态嵌入thread-control代替原交付链。

`output/supervisor-child-fault-reclaim/evidence.json`核GCC Debug/TCG/SMP2正常/还原50项、页92/92，SMP1为40项加10跳过、页71/71；
新case在两拓扑实际执行。将异常类别121比较改120、DEAD改DYING、页目标加1，分别明确该case/-22、-22、-12，各2项后fail-fast、
无外层超时。Python592项（24跳过），原consumer源码前缀保持、正常/还原Kernel字节一致，外置SMP2 Kernel/bundle身份不变。
未独立fresh、未跑Clang/Release或真机；此输入只含supervisor→fault child，不证明第三层nested-child或pre/post-start故障回滚。
下一步仍须确认三层引用组合的剩余消费者，再退旧runtime交付链，RT-003未完成。

## 外部packer的opaque尾部

`scripts/pack-root-bundle.py --opaque-tail <文件>`在root段数据后原样追加init自行解释的字节，不创建第二套Kernel索引、成员身份或认证链。
没有尾部时输出不变；有尾部时完整长度写入原`bundle_bytes`，并计入512KiB source预算与整页bundle mapping的相交检查。
CLI有界读取预算加一字节，超限/文件缺失在替换既有output之前失败。尾部定位和内容格式由init producer/consumer拥有，工具不猜测。

`output/root-bundle-opaque-tail/evidence.json`使用已执行的thread-lifecycle ELF与真实994B ring3 payload，CLI生成3120+994=4114B bundle，
root段记录和字节保持，原无尾部bundle逐字相等。实际编译并调用同一production index validator：完整输入接受，截断尾部拒绝且plan不变。
Host测试还覆盖完整预算边缘与尾部扩张后的mapping冲突；分别移除tail预算/范围检查会出现具体`ValueError not raised`断言。
Python594项（24跳过）。这是host存储路径证据，不是target EFI/import/map/init或QEMU执行；旧manifest/ESP/EFI/runtime consumer仍未退役。
init尚未从该尾部执行payload，不把工具增量算作RT-003完成或统一外置入口。

## init从public bundle mapping读取尾部

`root-bundle-tail`与`root-bundle-tail-bad`通过既有production Root Bundle路径运行外置layout member。Fixture producer单独生成NASM
syscall include、汇编真实`ring3_smoke.nasm`并调用packer追加尾部；这些文件仅在fixture output，不进入Kernel source/generated/link闭包。
init仅从public bootstrap取得完整bundle mapping，按当前外部producer的紧排root段规则定位尾部，检查实际剩余长度，逐字节计算FNV-1a。
FNV-1a只是读取证人，不是认证、防碰撞保证或authority；尾部定位规则只属于本fixture，不成为Kernel成员schema。

`output/root-bundle-tail-reader/evidence.json`核GCC Debug/TCG/SMP1，bundle10338B、tail偏移9344、994B实际payload摘要与旧运行输入一致。
正常退出0；坏例只翻最后一个尾部字节，root ELF及Kernel/closure完全相同，init退出287（尾部内容不符），runner正常完成，仅main_status
条件失败。精确坏例Gate接受同一坏bundle的287，还原又退出0；Python595项（24跳过）。本片没有启动payload，也不证明supervisor/child回收。
未独立fresh、未跑SMP2/Clang/Release。旧`root-bundle-layout`另跑得到root status0，但started_cpu_coverage unknown，runner因其
既有全机停止验收要求拒绝；该FAIL另归档，不合并成完整回归PASS。RT-003旧manifest/ESP/EFI/runtime链尚未退役。

## init从尾部启动真实payload

`root-bundle-tail-launch`复用上述索引和读取路径，`tail_launch.c`只消费public ABI：root domain创建payload process，DERIVE衰减domain，
将尾部复制到新memory object并封印RX，建立独立栈和只读bootstrap，创建并启动main thread，随后用有界PROCESS_WAIT消费normal退出记录。
代码和bootstrap的root staging mapping在启动前已撤销；成功WAIT后关闭本地handles，不把close解释成join或最终回收。
失败有payload process时先请求终止并有限WAIT，原断言码不被cleanup结果替换；这不是全局资源或nested-child排空保证。

原payload固定domain编号不适用于不同launcher的namespace，现从入口`rdi`指向的bootstrap offset 8读取实际child本地handle。
旧supervisor同步改为16字节bootstrap，并由已有spawn transaction的`bootstrap_tag=8`填入派生结果，Kernel ABI及spawn算法不变。
Payload现988B（前一读取切片为994B）；除domain输入前缀外，后续嵌套child构造、双token、进展标记、终止及close源码保持。

`output/root-bundle-tail-launch/evidence.json`核GCC Debug/TCG，11868B bundle中988B payload与旧integration运行输入逐字相同。
SMP1正常0、反转payload status预期293、精确坏例293、还原0；SMP2正常0，同production Kernel字节及closure identity。
将bootstrap domain字段改0另得到293、恢复0，证明执行者真实消费该字段；负例runner/QEMU正常完成，只有main_status条件失败。
原integration SMP2执行50项、页92/92，SMP1执行40项/跳过10项、页71/71；Python596项（24跳过）。Fresh源码复审已收口，未Clang/Release。

直接观察是root正常终态0及同payload字节；结合root的WAIT断言与payload源码，可推论payload完成了其原嵌套child事务。
这不证明nested-child最终回收、旧三层domain/额度/factory输入等价或pre/post-start失败回滚；原私有consumer和manifest/ESP/EFI链仍保留。
最容易被后续改动破坏的是bootstrap字段交付与RX复制源来自实际bundle尾部，不是重新嵌入guest；RT-003尚未完成。

## 启动切片复审与退役依赖

`output/root-bundle-tail-launch/fresh-review.md`仅作独立源码复审，未发现限定启动切片新增阻断缺陷；不提供独立build/QEMU/raw/hash验收。
父侧`review-closure.json`核受审canonical与当前`tail_launch.c`逐字一致，启动证据中的全部source摘要仍匹配，并记录实际consumer锚点。
B1处置为MEDIUM/DEFERRED：`tail_launch.c:fail`只对直接payload作一次TERMINATE与有限WAIT尝试，payload普通失败出口也不保证nested停止。
这与既有DEV-003限制一致；不在本切片引入parent-death cascade、lifetime scope或root持有nested handle的新协议。

仍需承接的输入分别是：

- `common.c:run_supervisor_reclaim`持有非root supervisor creator引用，在其DEAD后观察teardown并最后put；case再drain净页数。
  外置root WAIT和`thread.remote_stop`都不是同一三层输入的替代证据。
- `common_arch.c:integration_test_platform_start_supervised_smoke`建立三层domain、child cap额度32及smoke factory授权。
  同launcher的DEBUG_WRITE、ownership、child-fault不依赖boot runtime文件，故文件链退役不意味着可以删launcher。
- `smoke_supervisor.c:smoke_spawn`运行真实spawn transaction/backend；当前成功与UD2 child路径没有注入pre/post-start操作失败。
  `unittests/spawn_test.c:fault_rollback_test/success_and_post_start_test`已有fake backend覆盖，但只证明host状态机，不证明target回滚。
- `ring3_smoke.nasm`终止nested thread后关闭handles而不WAIT nested process。新增公开WAIT最多补terminal record，仍不能替代私有页/ref回收。

接替代输入须先保留上述非root观察对象与domain/factory组合，且不重新嵌入runtime payload冒充文件交付链迁移。
本次只收口复审与源码依赖映射，没有新增运行证据、删除consumer或退役transport；执行顺序仍只由RT-003维护。

## RT-003组合覆盖处置候选（REJECTED，保留组合测试并迁移）

处置：维护者要求有用的组合测试迁移而非因旧交付形式删除；下文原删除候选仅用于追溯，不产生实施授权或删除待办。
保留nested真实运行后停止、跨process引用关闭、上层退出与最终净页回收的同实例观察。不得将其降为分项PASS或root终态。

要解决的矛盾：外置init已执行原payload，而旧`thread_control_reclaim`仍为同一payload保留manifest/ESP/EFI/Kernel解释链。
如果把“旧组合必须逐字等价”当作退役前提，就只能继续保留该链，或再嵌入它、另造内部输入桥；后二者没有减少测试职责耦合。
但把旧case直接删掉也确实会少掉一次原三domain/factory下，supervisor→payload→active nested child的组合回收与调度交错观察。
这是测试覆盖取舍，不是已经证明新旧等价，也不改变任何production生命周期、authority或公共ABI。

原候选建议（已撤回）：在维护者确认覆盖差异后，退`common.thread_control_reclaim`及它唯一消费的旧runtime文件链，不新增另一份thread-control嵌入guest。
保留`common.debug_write_reclaim`、`common.ownership_reclaim`、`common.supervisor_child_fault_reclaim`及共享launcher：它们仍执行原三domain/factory、
非root supervisor DEAD/teardown/最后put与页drain。Ownership的nested process为INERT，child-fault仅两层活动process；不冒称承接active nested组合。
`thread.remote_stop`保普通最后线程双token/私有回收，外置thread-lifecycle保public双token/进展/WAIT，tail-launch保真实payload执行。
分开的消费者不能证明原同实例组合和交错；该覆盖明确退去，不建立全子树回收或失败cascade的新承诺。
具体少掉的窗口是：nested线程真实写入进展字后，撤父侧观察mapping、请求停止唯一线程、立即关闭跨process code/stack/thread/process引用，
payload与supervisor继续退出，最后观察整段净页数回到基线。某引用只在这个退出交错中滞留时，外置status0及分开的private case仍可能通过。
原case不WAIT nested，也不保证发出停止请求时它正在远端CPU运行；这里披露覆盖敏感性，不声称当前已有泄漏。

另一种取法是继续保留旧runtime case，直到能以真实外部输入接入非root私有观察。它保组合覆盖，但代价是当前旧链不退，或必须设计新的测试输入交付桥。
本候选不认可为退链方便而预建桥、复制guest或增加production观察ABI；若维护者认为组合不可退，则应把文件链退役明确延后。

删除前仍须：独立审查逐项寻找遗漏的唯一消费者；维护者确认组合覆盖损失；记录旧链缺文件的真实拒绝证人；producer/host preparation/runner/EFI/
manifest importer成对迁移，保production共用物理view/resource ledger。删除后以外置正常/坏例和保留私有case的具体DEAD/页负证验证，核catalog计数及
实际缺旧文件启动，不把仅host parser通过算cutover。Spawn target故障回滚仍是未证明范围，不将fake backend或UD2分类写成其替代证据。

生命周期独立源码复审见`output/runtime-retirement-candidate/lifecycle-review.md`，父侧核10份受审source/doc身份与返回时工作树一致。
L1为LOW/ACCEPTED，已具体展开上述窗口；L2为MEDIUM/DUPLICATE，重复既有B1，B1仍DEFERRED。报告支持讨论覆盖取舍，不建立删除授权。
交付链独立复审因provider响应超时失败，未生成报告，不能称两路复审完成；状态见同目录`review-status.json`。

当前迁移调查：三domain及32-slot额度可由public RESOURCE_DOMAIN_CREATE表达；现有tail-launch已执行payload，但跳过了原supervisor/spawn runtime，
须将该普通非root supervisor作为外部member接回后再比较组合。`integration_smoke_child_factory_authorized`只在process create时授予特定cookie的
DEBUG_WRITE，见`process.c:38–41,410–416`；不是thread-control组合所需的通用factory authority，不应强迫外置fixture复制它。
私有consumer的creator引用、DEAD/teardown及put后buddy drain尚无public ABI等价观察；RESOURCE_DOMAIN_CREATE有额度输入但无usage snapshot，
PROCESS_INSPECT只给公开state/identity/cookie。不能用quota或WAIT猜最终页回收，也不能让root main退出后再正常执行observer。
当前production与integration在`x86_64/main.c:224–234`分支启动，Root Bundle capture/import也排除integration；因此完整迁移不仅是修改payload地址。
先恢复外部supervisor及原domain/退出组合；旧私有case继续保覆盖，再在既有integration测试边界内明确同一外部输入的私有观察接线。
这是真实consumer的迁移问题，不因需要有限的测试适配就判它没有价值；观察接线仍需明确source closure、引用与终态时序后确认，不新增production syscall。

外部supervisor构建探针见`output/external-supervisor-build-probe/evidence.json`：独立编译原有7份C输入与原入口汇编，
使用现有userspace链接脚本，未调用Kernel构建或复制supervisor/spawn算法。GCC生成16936B flat镜像，入口0x400000、
单RX LOAD，链接脚本拒绝data/bss/relocation，最终无未解析符号；去掉spawn object时`spawn_transaction_run`等依赖明确导致链接失败。
两次正常构建镜像摘要相同。此探针只消除了独立构建障碍，尚未交付bundle或在target启动；原入口仍消费payload指针/长度与固定domain handle。
下一实现须参数化真实target本地domain输入，并保持原runtime退出组合，不把独立链接成功写成组合迁移完成。

外部supervisor启动切片已接线，证据见`output/external-supervisor-launch/evidence.json`。外部producer将两个64-bit长度、
原supervisor flat字节及原payload字节放入opaque tail；只有init解释该fixture格式。复用原supervisor/runtime/spawn实现，
external编译分支从三个word读取payload地址、长度与本namespace domain handle；旧入口仍接payload地址/长度并使用原固定handle。
原supervisor/payload domain额度由public RESOURCE_DOMAIN_CREATE建立，root为当前bootstrap domain且init保持存活；这与旧独立root-domain
及内核launcher直接分配对象的输入不完全相同。先derive一份不同用途且无DUPLICATE/REVOKE的domain占slot1，再交付真实payload domain，
正常成功可区分错误读取固定slot；spawn runtime的临时branch要求DUPLICATE/REVOKE，source及target派生权利显式包含两者。
不修改payload后续nested进展/停止/关闭引用/上层退出组合，不追加nested WAIT。占位handle只增加supervisor namespace输入，由其退出teardown关闭。
GCC Debug/TCG SMP1及SMP2正常status0；status预期坏例及实际domain字段0坏例各使root status293，runner正常结束且仅main_status条件失败，
各自精确坏退出码证人PASS，正常还原0。八次运行含旧direct payload回归，同Kernel/closure；七次新链同supervisor/payload tail。
Bundle29684B、supervisor16936B、payload988B，外部与旧direct payload逐字相同；内部SMP2 integration50执行/页92/92，Python598项（24跳过）。
目前public WAIT只观察supervisor正常退出，未接原creator引用、私有DEAD/teardown/最后put及整段buddy drain；旧私有case与transport仍保留。
失败出口仍只有限尝试直接supervisor终止，不能据此断言nested子树清理，DEV-003不关闭。本轮fresh源码复审已收口，10份受审源码身份匹配，
未确认新增阻断缺陷；报告称status坏例同时翻tail字节的表述REJECTED：`bundle_tail_bad`只对`bundle-tail-bad`成立，
七份supervisor运行归档tail逐字一致且摘要匹配。报告原文与处置归`fresh-review.md`/`review-closure.json`，未独立运行/Clang/Release。

## RT-003私有观察接线的执行时序候选

状态：`PROPOSED; MAINTAINER CONFIRMATION REQUIRED BEFORE IMPLEMENTATION`。

要解决的矛盾：普通supervisor退出后还须观察其DEAD/teardown、最后引用释放及整段净页回归；当前外部init紧接着退出，
`sched.c:63–91`立即进入root终态，正常Kernel控制流不再继续。不是把observer放到init退出后就能完成的工作。
`production_init_integration_launch()`复用实际builder并调用`root_main_start()`；`sched.c:534–537`要求真正root且只绑定一次，
不能将init改成普通process或在target reset root binding规避终态。现有root-bootstrap suite只运行启动前故障回滚，未提供成功root的并行私有观察。

建议方向：在现有integration边界内，经同一Root Bundle导入与root builder启动真正init；私有test thread在init仍存活时观察其普通supervisor。
外部fixture执行原组合并关闭自身持有的supervisor/code/stack/bootstrap/domain引用后，保持main存活，直至本轮私有测试的既有完成协议终止运行。
正常退出0的外置public Gate继续独立存在，不把它改成私有回收Gate，也不改变production root退出策略；一个boot只启动一次root。
私有观察保已有DEAD/address-space/thread/active-ref检查，最后put后不再读对象，然后有界drain；具体观察引用取得、释放线性化点和
以在用init为固定底座的页基线仍须逐项设计/独立审查，不把此方向确认当作未披露引用协议的授权。

代价：需接integration的真实Root Bundle输入/隔离前提与成功root启动，当前`main.c:201–205,224–234`、EFI测试文件输入和
`production_init.c:30–48`仍将两条lane分开，不能只加一个回收函数。避免另造test-only启动入口、公开私有回收syscall或扩大Kernel的成员解释职责。
不建议的捷径：新造测试文件桥继续绕过真实root，或让userspace调用私有观察API；前者仅复制旧组织入口，后者越过public ABI边界并增加长期接口负担。

验收须分别证真root启动及普通supervisor的私有回收：先保旧case，正常输入明确达到目标检查，再单独翻DEAD比较与页目标取得具体断言RED，
恢复同一输入并核源码/产物身份。Root提前退出、watchdog超时、缺隔离、对象未捕获都不算私有PASS；不声明完整root回收、全子树失败清理或DMA效果回收。
本节只有源码调查与候选，未新增启动/observer代码或运行证据；实现顺序仍由RT-003维护。
