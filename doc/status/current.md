# Zero 当前实现与迁移状态

本文只记录当前工作树的实现事实、已知限制、架构偏差和验证边界。历史Phase、review、commit、测试总数及旧里程碑由Git、
`doc/abi/checkpoints/`和必要的`doc/archive/`记录，不在本文复制。下一步只由`current_todo.md`维护。

## 项目与ABI状态

- Zero处于pre-production实验阶段，面向x86_64；当前没有稳定分叉、兼容承诺、独立稳定身份或真实硬件发布记录。
- KARCH-001至KARCH-012均已确认，全部当前接口和实现仍属于实验主线。
- Production与userspace test目标是同一Kernel按基本索引启动指定bundle的root，其余内容由root自行处理；不要求认证链、
  首验证器或专用verified launch。受限VT-d production lane的R5b外置bundle启动已验收闭合；
  Kernel closure隔离和完整root main thread终结路径仍未闭合，不能由该首切片Gate推导。
- Construction、Wait、Memory Slice、Endpoint、Call/Completion、Device、Native Image、Spawn和Registry使用各自实验身份或纪元。
  Registry Wire V1、Native Image Wire V1和Serial TX V1只是当前实验字节格式，不构成稳定承诺。
- 低端系统调用编号不再分配给任何入口，调用未分配编号由dispatcher返回`-ENOSYS`；`include/zero/abi.h`不再拥有系统调用编号，编号owner是`include/zero/experimental/`下按职责划分的区域头文件。Device V1对象保持生命周期清单规定的状态。
- 精确成熟度、编号分配、破坏性换代和稳定分叉规则只由`doc/abi/lifecycle.md`维护。

## 当前实现

### 执行、等待与IPC

- `root-supervisor-launch`已接外置init→普通supervisor→原spawn transaction→原runtime payload→active nested线程的真实执行链。
  supervisor与payload从opaque tail交付；外部fixture独立编译原算法，Kernel不解释新增成员格式。Bootstrap交付真实target本地domain handle，
  supervisor namespace先装不同用途的domain占slot1，防止旧固定handle误用仍成功；保原supervisor/payload domain额度及payload后续退出顺序。
  `output/external-supervisor-launch/evidence.json`核GCC Debug/TCG：SMP1正常0、SMP2正常0；status比较与domain字段0两类坏例均293，
  各自只失败main_status条件，精确293证人PASS、正常恢复0，同Kernel/closure与同supervisor/payload tail；bundle29684B、supervisor16936B、payload988B。
  旧外置direct payload与内部SMP2 integration回归PASS（50执行/页92/92），Python598项（24跳过）。本轮fresh源码复审已收口，
  10份受审源码摘要匹配，未确认新增阻断缺陷；父侧另核七份归档supervisor/payload tail逐字一致。
  证据见同目录`fresh-review.md`/`review-closure.json`；仅源码复审，未独立重跑或Clang/Release。
  新链目前只用public WAIT观测supervisor正常退出，不证明其最后引用或整段净页回收；私有observer仍在旧case，旧文件链未退。
  init保持存活期间等待supervisor，失败只尝试直接supervisor终止，不保证nested子树排空，DEV-003仍开放。

- `root-bundle-tail-launch`已从bundle尾部实际启动runtime payload，init使用public construction/memory/capability/WAIT；
  domain改为bootstrap交付child本地handle，旧supervisor同步迁移，payload现988B，后续事务源码不变。
  GCC Debug/TCG/SMP1正常0/坏比较293/精确坏例293/还原0，SMP2正常0；domain字段改0也使目标293，恢复0，同production Kernel/closure。
  旧integration两拓扑50项/页92/92与40+10跳过/页71/71，Python596项（24跳过）。证据见`output/root-bundle-tail-launch/evidence.json`。
  该历史切片Fresh源码复审已收口，归档时受审canonical及启动切片source摘要一致，见同目录`fresh-review.md`和`review-closure.json`；
  后续外部supervisor接线已修改共享launcher，不把旧复审提升为当前全文件复审；未独立运行/产物验收，未Clang/Release。
  B1为MEDIUM/DEFERRED：只对直接payload作有限清理尝试，不保证nested子树终止，既有DEV-003仍开放。
  公开WAIT不证明nested-child最终回收或旧factory输入等价，RT-003旧交付链及私有消费者仍保留。

- `root-bundle-tail`已在真实外置root从public bundle mapping逐字节读取原994B payload；10338B bundle的尾部偏移9344。
  GCC Debug/TCG/SMP1正常0、单字节坏输入287、精确坏例287、还原0，同Kernel/closure/root ELF，坏例仅main_status条件失败。
  Python595项（24跳过），证据见`output/root-bundle-tail-reader/evidence.json`；未启动payload，旧链仍保留。
  旧root-bundle-layout另跑因started_cpu_coverage unknown为FAIL，不称完整回归PASS；未独立fresh/SMP2/Clang/Release。

- 外部Root Bundle packer已支持`--opaque-tail`：真实994B runtime payload打入4114B跨页bundle，生产索引validator接受，
  截断尾部拒绝且不发布plan；tail预算/完整mapping范围检查分别有host负证。Python594项（24跳过），无尾部输出逐字不变。
  证据见`output/root-bundle-opaque-tail/evidence.json`；仅host打包/validator，未运行target或接init消费者，RT-003旧交付链仍保留。

- 新增`common.supervisor_child_fault_reclaim`，UD2 child经既有Ring 3 supervisor与WAIT/runtime收尾，supervisor正常退出121后
  核私有DEAD/teardown与最后put后页基线。GCC Debug/TCG正常/还原SMP2现在50项、页92/92；SMP1现在40+10跳过、页71/71，
  新case实际执行。异常类别/DEAD/页目标三负证分别-22/-22/-12，无外层超时；Python592项（24跳过）。
  证据见`output/supervisor-child-fault-reclaim/evidence.json`，外置Kernel/bundle身份不变；未独立fresh，不覆盖三层组合或spawn故障回滚。

- `thread.remote_stop`已补最后线程终止的私有输入：双suspend token/ESTALE经真实scheduler方法执行，在持有process creator引用时
  核完整DEAD/teardown，最后put后有界drain。GCC Debug/TCG/SMP2正常/还原49项，两个坏比较分别`remote_stop/-22`和`-12`，
  页92/92，无外层超时；SMP1该case跳过，不称该拓扑通过。Python591项（24跳过），外置Kernel/bundle摘要不变。
  证据见`output/remote-stop-private-reclaim/evidence.json`；未独立fresh复审，不代替public ABI/用户执行证人或旧三层组合，RT-003仍未完成。

- 私有supervisor回收判断已从arch launcher分离：`integration_test_platform_start_supervised_smoke`交付原creator引用，
  `common.c:run_supervisor_reclaim`等待、核DEAD/teardown并最后put；thread-control/debug/ownership各case随后核净页基线。
  原guest/domain/factory及真实runtime payload保持，源码区间对比与三组DEAD -22/页目标-12负证见
  `output/supervisor-reclaim-consumer/evidence.json`。GCC Debug/TCG两拓扑49/39+10跳过、页92/92和71/71，Python590项（24跳过），
  外置SMP2 Kernel/bundle摘要不变；fresh源码复审未发现新增引用缺陷，LOW文档finding已解决，报告见
  `output/supervisor-reclaim-consumer/fresh-review.md`。复审未独立执行或验收产物，亦不覆盖后续remote_stop改动；旧交付链退役仍由`RT-003`登记。

- 外置`user/integration/root_bundle/thread_lifecycle.c`新增普通public ABI跨process消费：root创建8-slot child domain、
  INERT target、sealed RX code与RW stack，以返回handle而非固定cap值创建target主线程；child用initial arguments在栈底写进展。
  parent将同一stack对象映射为只读观察页，核双suspend token、仅释放一个仍SUSPENDED/未执行、已消费token为ESTALE，
  最后释放第二token、有界单次load等child进展；撤观察mapping后THREAD_TERMINATE唯一线程，再通过公开WAIT核
  LAST_THREAD、cookie和winning identity，不断言其业务status或最终回收。失败先请求PROCESS_TERMINATE、有限等待再报告原断言。
  GCC Debug/TCG：`root-thread-lifecycle`与新增`root-thread-lifecycle-smp2`正常/还原退出0；进展283、token282、
  终止接受284、WAIT reason285四负证在SMP1明确FAIL，SMP2另核进展283，无外层超时；Kernel二进制/closure全相同。
  `output/root-cross-process-thread-control/evidence.json`绑定raw、bundle/ELF及源码；精确条件复核不是额外profile重执行。
  Python588项（24跳过），私有integration两拓扑仍49/39+10跳过、页92/92和71/71。fresh源码复审未发现可确认的新增缺陷，
  范围见同目录`fresh-review.md`，未独立重跑或验收raw/hash；旧payload/supervisor
  和私有DEAD/drain输入未删，外置测试采用8-slot独立child domain，不等同原runtime guest/domain组合或回收证明。

- Runtime payload交付链已沿Make producer、Scaffold manifest/ESP、EFI、boot view和supervisor consumer核实，
  见`doc/implementation/integration-runtime-payload-audit.md`及`output/runtime-payload-transport-audit/evidence.json`。
  真实restored payload为994字节，host writer/parser对七个profile的合法输入通过，缺失/同长度改字节均拒绝；
  六个未选择thread-control的profile仍要求payload。production bundle共用runtime物理view/resource ledger，
  不能连带删除；共享supervisor另有ownership/debug消费者。推进顺序由`current_todo.md`的`RT-*`维护。
  本步未改运行路径，未执行新的EFI或QEMU负例，不关闭统一启动或私有回收迁移。

- 原`common.smoke`已由`common.thread_control_reclaim`与`common.debug_write_reclaim`分别消费：
  thread-control保留原runtime payload与supervisor交付，DEBUG_WRITE EFAULT使用独立guest及同一既有factory。
  两case各自核supervisor DEAD和case-local页基线；thread事务、失败清理与child循环的源码区间保持，
  删除不参与oracle的三个debug marker及debug前缀中的单次yield，不宣称保留原调度交错或同guest组合覆盖。
  `output/thread-control-debug-split/evidence.json`核debug断言`debug_write_reclaim/-22`、进展phase35/
  `thread_control_reclaim/-22`及两case各自的`-12`页目标负证，均无外层超时且页92/92；还原后
  SMP2为49项，SMP1为39项加10拓扑跳过，Python586项（24跳过），外置thread-lifecycle退出0。
  runtime smoke文件/manifest/交付链仍在，未另作fresh复审，不关闭factory偏差或统一外置入口cutover。

- Smoke在child进展标记之后的READY/RUNNING重复检查及其THREAD_INSPECT请求权利已退，
  双token、共享页进展、跨process终止与回收路径保留。外置`thread_lifecycle.c`继续消费公共可运行状态，
  临时反转该检查取得main_status153，Scaffold明确因main_status条件FAIL；还原后退出0，三次输入的
  Kernel/closure相同。`output/smoke-runnable-state-pruning/evidence.json`还核缺失进展的phase35/
  `smoke/-22`、还原、两拓扑与Python585项（24跳过）。153并非该断言独占，定位须结合mutation输入；
  无新增exact-witness profile，未另作fresh复审，不关闭thread-control独立消费者或整体cutover。

- INERT ownership事务已从smoke拆至`ring3_ownership.nasm`与`common.ownership_reclaim`，原phase10..29
  源码逐字保持，普通RAM/NO_WRITE、DERIVE、alias跨MOVE及INERT target终止的顺序不变。
  独立consumer复用既有supervisor/factory和32-slot domain，单独核supervisor DEAD与case-local页基线；
  smoke的phase30起thread-control源码逐字保持，但两片现在各用一个guest/domain，不再提供原混合组合的覆盖。
  `output/ownership-reclaim-internal/evidence.json`核alias CLOSE反比较的phase25/`ownership_reclaim/-22`、
  错误页目标的`ownership_reclaim/-12`及还原；SMP2为48项，SMP1为38项加10拓扑跳过，页92/92与71/71，
  外置`root-cap-transfer`退出0，Python584项（24跳过）。仍为私有integration消费者，不关闭统一外置入口、factory或cutover；未另作fresh复审。

- Smoke的跨process child进展现在由已有栈页底部的对齐标记直接观测：child通过initial_argument1取得地址，
  父进程只读mapping以单次load检查，并在1秒单调时钟预算内yield等待；重复READY/RUNNING检查已退。
  正常路径在THREAD_TERMINATE前UNMAP观察mapping，恢复原终止时stack引用输入；进展失败出口也先请求终止child。
  `output/smoke-child-execution-progress/evidence.json`核错误值与零写入两次phase35/`smoke/-22`负证，
  各页数92/92、还原及两拓扑，外置`root-thread-lifecycle`退出0，Python583项（24跳过）。
  此标记只证明到达child写入点，不证明跨CPU迁移或全部子process的逐项终态；未改production机制，未另作fresh复审，cutover未闭。

- 剩余smoke已有case-local私有回收消费者：supervisor的DEAD、地址空间teardown及thread/active refs检查在
  最后process put前执行，随后`common.smoke`有界drain并核自身页基线；原guest、DERIVE/MOVE、双token和
  跨process终止输入保持。`output/smoke-case-local-reclaim/evidence.json`核DEAD→DYING的`smoke/-22`与
  错误页目标的`smoke/-12`负证、精确还原及两拓扑；Python582项中24跳过、其余通过。
  页基线只证明该环境中的净页数恢复，不提供每个子process的逐项终态或硬件effect证明；未另作fresh复审，整体cutover未闭。

- Integration的DEBUG_WRITE override已删除，现沿production dispatcher检查真实授权并复制用户输入。
  Smoke child沿既有factory取得授权，原EFAULT检查及三个marker正常执行；普通thread-exit guest
  用合法映射输入检查EPERM，保留xstate、THREAD_EXIT和owner-death消费者。未改变授权产生方式。
  `output/debug-write-production-dispatch/evidence.json`核旧override下的新断言RED、错误EFAULT预期RED，
  两次均为`endpoint_owner_exit/-22`；已还原，GCC Debug/TCG/dirty的SMP2为47项、SMP1为37项及10跳过，
  页基线92/92与71/71，`root-common-abi`退出0。Python581项中24跳过、其余通过。
  两种私有probe保留；生产native.debug接口、既有factory偏差及整体cutover未退役，未另作fresh复审。

- Smoke的两次SUSPENDED公共状态检查已退，由既有外置`thread_lifecycle.c`接住；
  内部仍执行双token获取、START、两次RESUME、跨process终止及回收，不宣称两者ownership等价。
  `output/smoke-thread-state-pruning/evidence.json`核同production Kernel/closure的0／151／151、
  内部TERMINATE比较反转的phase35／`smoke/-22`及还原重跑。151只负证首token消费后的比较。
  GCC Debug/TCG/dirty的SMP2为47项、SMP1为37项及10项拓扑跳过，页基线92/92与71/71；
  Python580项中24跳过、其余通过。未改production机制、未另作fresh复审，不关闭整体cutover。

- Smoke的phase25已由满额duplicate/filler-close循环收拢为一个alias跨MOVE并在转移后关闭，
  保留root-node带child的转移输入、INERT target终止和私有回收。满额MOVE与close恢复由
  既有外置`cap_quota_move.c`的显式8-slot domain承担，不再依赖共享domain恰好剩27个slot。
  `output/smoke-quota-loop-pruning/evidence.json`核同production Kernel/closure的0／167／167／181／181；
  反转内部alias CLOSE比较使phase25退出25、`smoke/-22`，已还原并重跑通过。
  本片只改phase25，前缀及phase26之后源码保持；GCC Debug/TCG/dirty的SMP2为47项、
  SMP1为37项及10项拓扑跳过，页基线92/92与71/71；Python579项中24跳过、其余通过。
  未改production机制、未另作fresh复审，不宣称保留旧高alias计数输入，也不关闭整体cutover。

- Smoke的RAM前缀已收拢为后续DERIVE的CREATE、MAP(R)、SEAL(NO_WRITE)准备，
  原RW→R及封印后恢复RW拒绝由既有外置`memory_object.c`承担；quota循环已按上项收拢，
  源/目标对象准备、capability rights/flags、跨process与回收消费者保留。
  `output/smoke-memory-prefix-pruning/evidence.json`核同production Kernel/closure的0／137／137及211回归；
  故意把新setup改回RW使seal阶段退出13、`smoke/-22`明确失败，源码还原并重跑通过。
  GCC Debug/TCG/dirty下SMP2的47项、SMP1的37项和10项拓扑跳过通过，页基线92/92与71/71；
  Python578项中24跳过、其余通过。未另作fresh复审，DEBUG_WRITE和整体integration cutover仍未退役。

- Smoke的THREAD_CREATE非法指针、短尺寸、未知epoch和flags重复检查已删除，由既有外置
  `thread_lifecycle.c`接住；正常创建、双suspend token、终止/close和私有页回收路径保持。
  旧epoch输入3、外置输入`UINT16_MAX`均命中同一version不等分支；不宣称输入字节相同。
  `output/thread-create-rejections-external/bundle-pair.json`核同Kernel/closure的0／197／197／213／213，
  197只负证短尺寸比较，213只负证输入指针EFAULT比较；epoch/flags正常执行，未各自另作target负证。
  GCC Debug/TCG/dirty下内部SMP2的47项、SMP1的37项和10项拓扑跳过通过，页基线92/92与71/71；
  Python577项中24跳过、其余通过。未另作fresh复审；DEBUG_WRITE override已按上项退，整体cutover仍待处置。

- Smoke的未分配分派检查已迁至外置`common_abi.c`：正常路径要求9、10、22和`0x7fffffff`返回ENOSYS，
  不为这些编号建立永久占位；smoke中的重复检查及local legacy编号定义已删除，其construction/ownership路径仍保留。
  `output/common-unallocated-external/bundle-pair.json`核同Kernel/closure的0／279／279及旧263／98证人回归，
  重算实际Kernel、bundle与raw serial摘要；ELF唯一`setne`→`sete`只负证循环首次编号9的比较。
  GCC Debug/TCG/dirty下SMP2的47项、SMP1的37项和10项拓扑跳过通过，页基线92/92与71/71；
  Python576项中24跳过、其余通过。未另作fresh复审；dispatcher、统一外置入口和整体cutover未闭合。

- Integration syscall选择已收拢至`src/integration/hooks.c`：THREAD_YIELD直接查询wait注入的typed结果，
  未接管时回到production dispatcher；其余调用直接交architecture transport。
  wait fixture不再include或转发transport，transport不再接受yield callback；旧frame wrapper和callback typedef已删除。
  `output/syscall-transport-decoupling-internal/evidence.json`核GCC Debug/TCG/SMP2的47项、SMP1的37项和10项拓扑跳过，
  页基线92/92与71/71；分别破坏wait返回值传递和frame probe转发，明确`wait_early_wake/-22`与`syscall_frame_reclaim/-22`，
  源码还原重跑通过。`qemu-wait-operation`另核两个formal callback，Python575项中24跳过、其余通过。
  wait协议与两个私有probe保持；DEBUG_WRITE现沿production分派，本wait切片未另作fresh复审或外置production回归。

- `common.syscall_frame_reclaim`独立消费原smoke开头的六参数int80 frame和callee-saved sentinel，
  同一组常量已迁至专用`ring3_syscall_frame.nasm`；smoke不再调用frame probe。
  消费者核NORMAL/status0、DEAD及地址空间/thread/active ref/映射/account拆除，释放process creator后有界drain到页基线。
  `output/syscall-frame-reclaim-internal/evidence.json`核GCC Debug/TCG/SMP2的47项、SMP1的37项和10项拓扑跳过，
  页基线分别92/92和71/71；R9上32位比较、R15 sentinel比较、DEAD判据分别负证`syscall_frame_reclaim/-22`，
  还原后重跑通过。Python574项中24跳过、其余通过；未另作fresh复审或外置production回归。
  六参数probe仍由integration私有transport提供，不新增公共ABI；此片只拆分消费者，不退役probe、旧dispatcher或嵌入guest入口。

- `wait_operation.wait_early_wake`已接独立私有终态/回收检查，保留原registration hook的
  complete、连续两次wake、block/finish/frame-complete路径及同一guest，核NORMAL/CONDITION、
  DEAD、地址空间/thread/active ref/映射/account拆除，释放process creator后有界drain，
  同时核页基线与`wait_operation_pending()==0`，不把页数相等当wait延迟清理已完成。
  最后一个调用者迁出后，`integration_test_platform_run_guest`声明/定义、`do_test_ring3`
  及其专用`create_test_process`wrapper已删除；guest/create/wait/drain机制和其他消费者仍保留。
  `output/early-wake-reclaim-internal/evidence.json`核active SMP2/SMP1、要求DYING的
  `wait_early_wake/-22`负证（early仍成立）、源码还原重跑；wait-operation-only另核两个formal callback回归，
  该focused集合不包含early-wake。Python573项中24跳过、其余通过；未改production协议/ABI，
  未另跑外置production或fresh复审；六参数frame现由上条接住，直接probe/旧dispatcher及整体cutover仍未关闭。

- 内部`common.ud_fault_reclaim`/`common.gp_fault_reclaim`接管原UD2/CLI guest，
  核USER_FAULT、status分别为-6/-13、vector6/13、fault address0及入口RIP`0x400000`，
  持process creator引用核DEAD与地址空间/thread/active ref/映射/account拆除，最终put后drain到页基线。
  不额外持code/stack引用，原ud/gp wrapper及注册已替换；两个guest仍供此私有消费者使用。
  `output/instruction-fault-reclaim-internal/evidence.json`核SMP2/SMP1及两个分别要求DYING的
  `ud_fault_reclaim/-22`、`gp_fault_reclaim/-22`负证，真实fault仍成立，源码还原重跑通过。
  外置正常0/exact203回归通过；exact203仍只负证公共PF比较，不替UD/GP各自负证。
  Python572项中24跳过、其余通过；未改production机制/ABI，未另作fresh复审，不关闭整体cutover。

- 内部`memory.copyout_reclaim`接管旧`copy_to_user`wrapper的同一guest，直接probe调用
  production `copy_to_user`，guest核RW写入、未映射/RX两次EFAULT后正常退出。
  独立消费者核NORMAL/status0、无终态fault、DEAD及地址空间/thread/active ref/映射/account拆除，
  释放process creator后有界drain到页基线；不额外保留code/stack引用。
  `output/copyout-reclaim-internal/evidence.json`核SMP2/SMP1、要求DYING的具体`copyout_reclaim/-22`负证
  （recovered仍为1）、源码还原重跑及外置0/exact271回归；Python571项中24跳过、其余通过。
  原直接probe和guest仍有此私有消费者，未退役；内部正常0支持三个guest断言均成立，
  不是各次fault的独立硬件trace。未改production机制/ABI，未另作fresh复审，不判整体cutover完成。

- 内部`memory.self_unmap_reclaim`和`memory.self_stack_reclaim`接管原两种self-cap guest，
  专用`run_self_return_reclaim`核返回检查拒绝：USER_FAULT/-EFAULT、vector/address为零、
  saved RIP分别为`0x400011`/`0x400016`，与实际INT后UD2位置一致，不当作硬件#PF。
  持process creator引用核DEAD、地址空间/thread/active ref/页表/映射/account拆除，
  最终put后有界drain到页基线；不额外保留code/stack引用。原wrapper函数/注册已退，guest仍有私有消费者。
  `output/self-return-reclaim-internal/evidence.json`核六次内部运行和外置0/exact247/exact251回归，
  两个负证分别只让对应输入要求DYING，返回拒绝仍成立而各自`self_unmap_reclaim/-22`、
  `self_stack_reclaim/-22`明确失败；两次均按源码还原，最终重跑通过。
  GCC Debug／TCG／dirty：SMP2 executed/skipped/failures=46/0/0、pages92/92；
  SMP1为36/10/0、pages71/71；Python570项中24跳过、其余通过。未改production机制/ABI，未另作fresh复审。
  负证仅覆盖各自process终态比较，不独立负证全部拆除/回收断言；无真实跨CPU执行、全机quiesce或DMA回收结论。
  本组私有消费者已接，不自动关闭共享helper其它消费者、进展P2或整体cutover。

- 内部`memory.nx_fault_reclaim`接管旧`memory.nx_stack_exec`的同一CALL RSP输入，
  核USER_FAULT/vector14/status及栈执行目标的fault address/RIP，持process creator引用核
  PROCESS_DEAD、ADDRESS_SPACE_DEAD、thread/active ref为零、页表/映射/account拆除；
  释放process引用后有界drain到buddy页基线。不额外持code/stack引用，保留原mapping最后引用路径。
  旧wrapper函数和注册已退，原guest仍有该专用私有消费者；公开ABI命题仍由外置`user_fault.c`负责。
  `output/nx-fault-reclaim-internal/evidence.json`核五次内部运行及外置0/exact243回归，
  故意要求DYING时fault仍成立而终态比较失败，明确`nx_fault_reclaim/-22`；源码按摘要还原重跑通过。
  GCC Debug／TCG／dirty：SMP2 executed/skipped/failures=46/0/0、pages92/92；
  SMP1为36/10/0、pages71/71；Python569项中24跳过、其余通过。未改production机制/ABI，未另作fresh复审。
  负证仅覆盖process终态比较，不独立负证全部拆除/回收断言；不证明真实跨CPU执行、全机quiesce或DMA回收。
  返回检查的私有teardown已由上条另接，旧入口及其它消费者仍待，不关闭全部进展P2或整体cutover。

- 内部`memory.sealed_fault_reclaim`接管旧`memory.sealed_write`的真实ring3代码首字节写入输入，
  不再通过通用run_guest wrapper消费终态。两轮独立process/code先核真实#PF及DEAD/地址空间拆除，
  一轮不留额外code引用；另一轮保留loader的creator引用，核初始sealed RX映射及强引用2，
  DEAD后object映射为空、无operation、seal仍在、目标首字节未改、强引用仅余creator的1。
  最终put后不再读取code，两轮均有界drain到buddy页基线。guest仍由该独立私有消费者使用。
  `output/sealed-fault-reclaim-internal/evidence.json`核五次内部运行和外置0/exact235/exact239回归；
  故意要求最终code_refs为2时真实fault/DEAD/映射拆除仍成立，明确`sealed_fault_reclaim/-22`，
  源码按摘要还原重跑通过；该坏例仅负证引用比较，不独立负证所有state/seal/内容断言。
  GCC Debug／TCG／dirty：SMP2 executed/skipped/failures=46/0/0、pages92/92；
  SMP1为36/10/0、pages71/71；Python568项中24跳过、其余通过。未改production机制/ABI。
  sealed写fault、NX与返回检查私有回收已有专用消费者；不证明真实跨CPU执行、全机quiesce或DMA回收，
  未另作fresh复审，不关闭整体cutover或全部特殊映射进展P2。

- 既有内部`memory.mapped_cap_exit`补全两轮独立对象的回收观测：先不持检查引用，保留
  capability/mapping最后引用释放路径；再持一个lookup引用，核映射存在且强引用为3，
  process到DEAD后地址空间/页表/account拆除、object映射为空且无operation、强引用仅余检查引用1。
  两轮各自在释放引用后有界drain并核buddy页基线；不在最后一个引用释放后读取object。
  `output/mapped-cap-exit-internal/evidence.json`核基线、SMP2/SMP1、错误引用数比较及源码还原重跑；
  故意要求2时，实际refs=1/mappings_empty=1/idle=1，`mapped_cap_exit/-22`明确test-fail，非timeout。
  GCC Debug／TCG／dirty：SMP2 executed/skipped/failures=46/0/0、pages92/92；
  SMP1为36/10/0、pages71/71；Python567项中24跳过、其余通过，外置RAM正常0/exact137回归通过。
  此片未改production机制/ABI、未将该私有case外置或退役；INERT输入不证明用户线程退出、跨CPU TLB竞态，
  不以普通RAM回收替代sealed等特殊映射teardown，不建立全机quiesce/DMA回收或整体cutover完成。

- 内部`process.fault_dead_reclaim`接管旧`common.kernel_half_fault`的真实ring3 #PF输入，
  显式核PROCESS_DEAD、ADDRESS_SPACE_DEAD、thread/active ref为零、页表/映射/account已拆除；
  释放creator引用后再有界drain并核buddy页基线。旧common注册与函数删除，active仍46项。
  `output/fault-dead-reclaim-internal/evidence.json`绑定基线、SMP2/SMP1、错误终态比较及源码还原后的运行；
  错误要求DYING时真实fault成立而DEAD比较失败，target以`fault_dead_reclaim/-22`报告test-fail，非timeout。
  GCC Debug／TCG／dirty：SMP2 executed/skipped/failures=46/0/0、pages92/92；
  SMP1 executed/skipped/failures=36/10/0、pages71/71；
  Python566项中24跳过、其余通过，外置fault正常0和exact203回归通过。未改production机制/ABI。
  这是私有进展/回收首片，不以公开WAIT或root终态为oracle；不证明全机quiesce、DMA回收或真实跨CPU执行，
  不自动退役各memory guest的特殊映射/封印teardown；旧dispatcher、guest/helper及整体cutover仍未退役。
  repository为17/18，license inventory拒绝untracked/unstaged及index snapshot worktree差异；
  未暂存规避该失败，不作为clean milestone。

- FUTEX_WAIT第五参数的WAIT_BIND权限子片已接`futex_abi.c`：创建只有CANCEL/CLOSE的合法token，
  expected=8、word=7、deadline=0时传入该handle须返回EPERM；随后同handle的CANCEL和CLOSE均成功。
  当前生产路径先bind再检查word，若忽略第五参数则返回EAGAIN，不会阻塞；反汇编确认创建返回值完整传入R8。
  `output/futex-token-rights-external/bundle-pair.json`绑定同Kernel/closure的0／275／275及267／5回归，
  raw serial与实际bundle/build摘要已核；ELF唯一`0x12d4`的`setne`→`sete`只负证EPERM比较，未负证后续CANCEL/CLOSE。
  Python565项中24跳过、其余通过；GCC Debug／TCG／SMP1、dirty/PARTIAL；未改Kernel/公共契约，未另作fresh复审。
  此片补实际公共参数消费者，不等价替代旧六个任意sentinel的frame检查，旧transport和内部回收消费者仍保留。

- 未映射copyout公共子片已接`user_copy.c`：root打开现有catalog并读取一个view的非空记录，
  RAM页MAP后写入逐字节相反值，再UNMAP；VIEW_DESCRIBE向同一地址输出须返回EFAULT。
  随后映回RW，使用相同view/cursor/输出地址/capacity成功写回，并逐字节核对基准记录；不申请设备effect。
  当前`discovery_capability.c`直接copy_to_user，无输出WRITE预检或descriptor copyin，源码链支持真实未映射写fault-fixup。
  不把EFAULT单独当作fault trace，也不证明跨页copyout原子性。正常路径执行恢复与close，271在首次EFAULT比较处早退。
  `output/user-copy-unmapped-external/bundle-pair.json`绑定同Kernel/closure的0／271／271及RX259回归；
  raw serial与实际bundle/build摘要已核，ELF唯一`0x11e9`的`setne`→`sete`只负证未映射EFAULT比较。
  Python564项中24跳过、其余通过；GCC Debug／TCG／SMP1、dirty/PARTIAL；未另作fresh复审。
  旧copy_to_user的内部DEAD推进、额外reaper drain及页基线仍由旧wrapper/helper承担，未关闭整体cutover。

- FUTEX_WAIT六参数生产路径补高位拒绝检查：`futex_abi.c`分别把第三flags与第六reserved设为
  `0x100000000`，其余参数合法且expected=8、word=7，要求EINVAL；若高位截断为零则mismatch返回EAGAIN，
  不会进入等待。反汇编确认RDX左移32位及R9的movabs输入，不改Kernel或公共契约。
  `output/futex-argument-width-external/bundle-pair.json`绑定同Kernel/closure的0／267／267／5，
  raw serial、实际bundle与build摘要已核；ELF唯一`0x1191`处`setne`→`sete`只负证第六reserved返回值比较。
  第三flags比较及后续token/取消路径未独立负证；不能据此声称六个任意sentinel的内部frame检查已等价迁移。
  Python562项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL；未另作fresh复审，旧probe保留。

- 旧smoke的六个callee-saved寄存器检查已接`common_abi.c`的外置执行路径；独立汇编helper先保存C调用者
  现场，以当前未分配编号22的ENOSYS返回及真实THREAD_YIELD返回分别检查RBX/RBP/R12–R15，再恢复现场。
  不新增稳定ABI承诺，不用inline asm的clobber声明推断实际破坏，也不声称yield必发生线程切换。
  `output/common-register-external/bundle-pair.json`绑定本片源码及同Kernel/closure的0／263／263／98，
  raw serial、实际bundle与build摘要已核；ELF唯一`0x104f`处`jne`→`je`反转首次RBX比较。
  263在未分配编号调用后即退出，不独立负证其余寄存器或yield路径；正常路径执行两次完整检查。
  Python561项中24跳过、其余通过，GCC Debug／TCG／SMP1、dirty/PARTIAL；未另作fresh复审。
  六参数的Kernel frame检查及其余内部覆盖仍由旧smoke/probe承担，whole wrapper和transport未退役。

- RX页copyout公共子片已接`process_inspect.c`：完整合法descriptor写入独立页，PROTECT(R)、
  SEAL(NO_WRITE|EXEC_FINAL)、PROTECT(RX)后PROCESS_INSPECT返回EFAULT；逐字节核最终内容未变，
  正常可写descriptor随后inspect成功，再继续原终止/WAIT/退出后inspect检查。
  `output/process-inspect-rx-copyout-external/bundle-pair.json`绑定该片源码快照、同Kernel/closure的0／259／259／231／134，
  raw serial及bundle/build摘要已核；ELF唯一`0x13fb`处`setne`→`sete`只负证RX的EFAULT比较，未独立负证后续内容/清理。
  Python560项中24跳过、其余通过；GCC Debug／TCG／SMP1、dirty、closure PARTIAL，无Kernel/ABI改变。
  `deleg_28a2e17f`定向fresh源码/既有反汇编复审无修复项；未独立重核raw serial/hash或重跑构建/QEMU。
  当前源码链支持真实写fault-fixup归因，259本身不能排除未来新增WRITE预检直接返回EFAULT。
  最终内容不变不证明通用copyout原子性；未映射写入已接后续user_copy子片，内部进展/回收仍需旧wrapper。

- self-protect-stack公共子片已接`user_fault.c`第七child：目标namespace只持stack的MEMORY_PROTECT handle，
  实际降为READ，code仍RX；公开WAIT核USER_FAULT/-EFAULT、vector/address为0、RIP为int后`0x3100010`，
  并核cookie/identity及重复记录。同Kernel/closure的0／251／251／247／243归档在
  `output/user-self-protect-stack-external/bundle-pair.json`，绑定该片源码快照；raw serial及bundle/build摘要已核。
  251只反转第七case的vector比较，ELF唯一`0x162c`的`setne`→`sete`，不独立负证后续字段/cleanup。
  Python559项中24跳过、其余通过；GCC Debug／TCG／SMP1、dirty、closure PARTIAL，无Kernel/ABI改变。
  `deleg_0e0c572d`fresh源码复审无阻断finding，确认该片独立覆盖RSP失去WRITE的返回检查、目标namespace
  最小权限及保存RIP；核该片源码/raw serial摘要与归档identity、既有反汇编，未构建或重跑QEMU。
  251的后续字段/cleanup限制不变；私有DEAD/回收已接上方`memory.self_stack_reclaim`，旧wrapper/注册已退，guest仍有私有消费者。

- self-unmap返回检查公共子片已接`user_fault.c`第六child：root将code的MEMORY_MAP handle
  DERIVE至目标namespace，并经initial_argument0交给child；child真实MEMORY_UNMAP自身代码，
  公开WAIT要求USER_FAULT、status=-EFAULT、vector/address为0、RIP为int后返回位置，并核cookie、identity及重复记录。
  正常流程覆盖返回检查终止，不把它描述成硬件#PF；若错误允许返回，后续UD2或取指#PF均不满足此oracle。
  `output/user-self-unmap-external/bundle-pair.json`绑定该片源码快照、同Kernel/closure的0／247／247及243／239回归；
  raw serial和实际bundle/build-input摘要已核，现有ELF无relocation。247仅反转第六case的vector==0比较，
  唯一file offset`0x15bf`的`setne`→`sete`，不独立负证后续status/RIP、重复WAIT或cleanup。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python558项中24跳过、其余通过。
  `deleg_47639e0b`定向fresh无新增阻断finding，核该片源码/既有ELF、五份serial/bundle摘要及归档identity，
  未独立重算Kernel artifact摘要或重跑。当前`process_wait.c:282–303`确实等到DEAD才读记录，
  不是仅冻结首因便返回；该源码事实不建立join或最终回收承诺。私有进展/回收已接上方`memory.self_unmap_reclaim`，
  旧wrapper/注册已退，guest仍有该私有消费者；原复审不外推后续self-protect-stack增量。

- NX栈公共子片已接`user_fault.c`：child在独立RW栈上写RET并实际call该地址，root公开WAIT核
  USER_FAULT/vector14/status、fault address和RIP均`0x3201fe0`、cookie及重复记录一致；若错误允许执行，
  RET后UD2将产生不同vector。该片五个case均有独立stack，不拿WAIT当join。
  `output/user-nx-stack-external/bundle-pair.json`绑定该片源码快照、同Kernel/closure的0／243／243及239／235／203证人回归，
  raw serial与实际bundle/build-input摘要已核；坏例唯一file offset`0x14c4`的`setne`→`sete`，
  243只负证NX case的vector比较，不独立负证后续字段、重复WAIT或cleanup；public record不提供#PF error code。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python557项中24跳过、其余通过。
  `deleg_744d9df3`定向fresh源码复审无新增阻断finding；未独立重验运行归档、不外推后续self-unmap增量。
  私有进展/回收已由上方`memory.nx_fault_reclaim`接管；旧nx_stack_exec wrapper/注册已退，guest仍有该私有消费者。

- 封印后恢复WRITE的复审P2已补公开证人：`user_fault.c`每个code对象先PROTECT(R)，再SEAL
  `NO_WRITE|EXEC_FINAL`，以同handle请求PROTECT(RW)并要求`EPERM`，之后继续原RX映射与真实用户异常检查。
  `output/user-seal-protect-external/bundle-pair.json`绑定该片源码快照、同Kernel/closure的0／239／239及235／203证人回归，
  raw serial与实际bundle/build-input摘要已核。坏例仅file offset`0x1225`的`setne`→`sete`；239在首对象比较退出，
  不独立负证后续对象、child fault或清理。GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；
  Python556项中24跳过、其余通过。该P2为`ACCEPTED`，补证闭合；`deleg_2c155bd1`定向修复复审无新增finding，
  独立核对当前源码、实际bundle/build hashes、raw serial重解与manifest条件、现有ELF唯一差异，未重新执行；
  fault→PROCESS_DEAD的P2仍`DEFERRED`：私有#PF、sealed写fault、NX与返回检查已有专用回收消费者，尚未汇总fresh复审，
  不扩大公共WAIT语义。

- 已接sealed RX代码页真实写入的公共子片：`user_fault.c`追加child实际写代码首字节，沿公开
  CREATE/MAP/PROTECT/SEAL/MAP_INTO_PROCESS建立映射；root用PROCESS_WAIT核USER_FAULT、vector14、
  status、故障地址`0x3100000`、故障指令地址和cookie，并检查重复WAIT记录一致。
  `output/user-sealed-write-external/bundle-pair.json`绑定该片源码快照、同Kernel/closure的0／235／235及原203证人回归；
  raw serial与实际bundle/build-input摘要已核。坏例唯一ELF差异为file offset`0x1466`的`setne`→`sete`，
  235只负证vector比较，不独立负证后续字段、重复WAIT或cleanup；public record未提供#PF error code。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL，Python555项中24跳过、其余通过。
  `deleg_7e51077e`定向fresh复审无阻断，核对当前源码hash、既有raw serial/hash及ELF唯一差异；未重新执行。
  该次复审两项P2：同一`NO_WRITE|EXEC_FINAL`对象封印后PROTECT(RW)拒绝已按上条补证，
  fault→PROCESS_DEAD的P2仍`DEFERRED`；sealed写fault私有回收已接上方`memory.sealed_fault_reclaim`，其它特殊映射仍待。
  公共片负责用户可观察写故障与退出记录；旧`memory.sealed_write`注册及wrapper函数已退，guest仍有该私有消费者；NX公共增量见上条。

- 只读页copyout公共子片已接`process_inspect.c`：合法descriptor的输入读取成功，PROCESS_INSPECT后续
  `copy_to_user`在只读页写入时返回`EFAULT`；逐字节确认原输入未变，恢复RW后同输入成功并核INERT/identity/cookie。
  `output/process-inspect-copyout-external/bundle-pair.json`绑定当前源码与同Kernel的0／231／231及原134证人回归，
  raw serial、实际bundle/build-input摘要已核；坏例仅期望`EFAULT`改为`EINVAL`，只失败于`main_status`，exact231通过。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL，Python554项中24跳过、其余通过。
  `deleg_f8823fd6`定向fresh源码/现有ELF复审无必须修复项；raw serial与全部hash独立重校命令被拒绝，未执行或重试。
  产物核验仍引用父侧此前直接证据，独立完整核验未完成；fault-fixup归因由当前代码路径与运行结果支持，不是独立fault trace。
  字节比较只证明失败后最终可观察内容不变，不证明通用copyout原子性；成功后仅核INERT/identity/cookie，不宣称全字段输出复核。
  231早退不负证后续字节检查/RW恢复；该片只覆盖R，RX权限组合另有上条公共补证。
  未映射写入与跨页部分输出未替代，旧copyout probe/wrapper保留。

- Quota8 MOVE的target消费已接入`cap_quota_move.c`：保留同domain满额MOVE、源`ESTALE`、仍满额及六项关闭/重填检查，
  client通过control页发布MOVE返回的target本地handle，Root acquire读取并在client公开WAIT成功后启动target真实MAP/读nonce。
  两个进程各有独立8KiB栈，thread额度改为2以不依赖退出即时回收，cap-entry额度仍为8；target消费时不宣称domain仍满额。
  target自行PROCESS_EXIT，Root以公开WAIT核NORMAL/cookie并转发结果，移除原INERT target的TERMINATE清理/right。
  `output/cap-quota-target-external/bundle-pair.json`绑定当前源码、同Kernel的0／225／225及167／181证人回归；
  raw serial、实际bundle/build-input摘要已重核，坏例仅`main_status`失败。225只翻转target内容比较，不独立负证后续cleanup。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python552项中24跳过、其余通过。
  `deleg_a379681b`定向fresh源码复审无阻断；其hash/raw serial及ELF组合复核命令被拒绝，未执行或换途径重试。
  产物核验仍引用父侧此前直接证据，不能称独立产物复核完成；增量保留该验收限制，旧整体smoke及最终回收覆盖仍保留。
  同输入TCG SMP2补验为0／225／225，配置单测确认只改变`ZERO_QEMU_SMP`；
  `output/cap-quota-target-smp2-external/bundle-pair.json`逐项核对SMP1/SMP2 bundle、Kernel/closure identity相同，
  raw serial与产物摘要已重核；Python553项中24跳过、其余通过。不证明实际跨CPU执行、线程迁移或所有并发窗口。

- Capability target消费增量已接入`cap_transfer.c`：target真实读取父预装mapping，再用DERIVE本地handle解除它、
  重映射并读取同一内容；用MOVE本地handle映射另一object、读取不同内容，最后逐个unmap/close并自行PROCESS_EXIT。
  Root以公开WAIT检查NORMAL/cookie并转发child结果，保留原MOVE源handle的`ESTALE`检查；不再对已退出target执行TERMINATE。
  `output/cap-transfer-use-external/bundle-pair.json`绑定同Kernel正常0／坏target MAP接受分支218／exact218及原147回归，
  raw serial重解、实际bundle及全部build-input摘要已核验；GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL。
  Python549项中24跳过、其余通过；218在MOVE MAP成功后退出，不独立负证随后MOVE内容或cleanup。
  `deleg_e4c5d58d`定向fresh源码/反汇编/归档复核无阻断，父侧重核当前源码与产物后公共增量收口；复审未独立重跑。
  payload未使用用户栈，只证明独立栈配置；这不是quota8满额MOVE场景的target消费或最终回收证据，旧整体smoke保留。
  后续已补MOVE内容比较的独立219证人：仅将`0x1000090`处`jne`翻转为`je`，不改变MAP参数或内容nonce。
  `output/cap-transfer-content-external/bundle-pair.json`绑定当前源码及同Kernel的0／219／219／218／147，
  raw serial、bundle与build-input摘要已重核；坏例只失败于`main_status`，exact219通过，Python551项中24跳过、其余通过。
  该证人验证MOVE内容比较及child结果转发；后续cleanup仍未独立负证，本小增量未另作fresh复审。

- Endpoint owner最后线程退出的公共检查已接入`endpoint_owner.c`：receiver公开登记后，启动owner唯一线程执行
  `THREAD_EXIT`，经PROCESS_WAIT确认LAST_THREAD原因、flag、identity及cookie，再检查receiver的`EOBJCLOSED`、
  owner-death cause和waiter最终清空；不授予owner TERMINATE right，观测期间仍持有owner capability。
  `output/endpoint-owner-exit-external/bundle-pair.json`绑定同Kernel正常0／坏返回预期214／exact214，
  原INERT owner终止0及127证人回归，raw serial和实际bundle/build-input摘要已核验。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python548项中24跳过、其余通过。
  214只负证receiver返回比较，后续detach/cause检查有正常路径证据；`deleg_69e5a3a1`定向fresh复审无阻断，
  父context重核配对Kernel、source/bundle/serial摘要后关闭限定公共子片；identity非零检查不证明精确身份匹配。
  LAST_THREAD不作业务status成功判断，旧内部页基线、私有退出状态和最终回收覆盖仍保留，wrapper不整组退役。
  双CPU补验使用同一已复审源码/bundle，只改变`ZERO_QEMU_SMP`：TCG SMP2正常0／坏214／exact214为PASS/FAIL/PASS，
  `output/endpoint-owner-exit-smp2-external/bundle-pair.json`逐项绑定SMP1相同bundle、Kernel与closure identity，
  原始serial重解及实际receipt的SMP2配置已核验；配置单测确认build/conditions不变，Python550项中24跳过、其余通过。
  这只证明双CPU配置下的该子片，不证明实际线程迁移、全部跨CPU路径或全机原子停止。

- 旧smoke的THREAD_CREATE不可读descriptor公共检查已补入`thread_lifecycle.c`：指定`0x500000`用户地址返回`EFAULT`，
  之后继续原framing、双token、worker及terminate路径；Kernel与ABI未改。
  `output/thread-pointer-external/bundle-pair.json`绑定同Kernel正常0／坏返回预期213／exact213及原197/151回归，
  raw serial重解、实际bundle及build-input摘要已核验；GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL。
  Python547项中24跳过、其余通过；213只负证descriptor输入拒绝，不替代直接copyout fault-fixup或最终回收。

- 旧加载器的基础保护输入检查已补入外置`memory_object.c`：零保护MAP与仅WRITE的PROTECT返回`EINVAL`，
  未seal时R→RW恢复后实际写入/读取成功，再继续原seal及remap路径；未改Kernel或ABI。
  `output/memory-validation-external/bundle-pair.json`绑定同Kernel正常0／坏零保护MAP预期211／exact211及原137回归，
  原始serial、实际bundle和build-input摘要已核验。GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；
  Python546项中24跳过、其余通过。211只负证首项MAP返回比较；私有地址翻译、构造与最终回收覆盖仍保留。

- common的三个用户异常公共检查已接外置`user_fault.c`：独立child读取指定kernel half地址、执行UD2或CLI，
  root仅经公开PROCESS_WAIT检查USER_FAULT、status/vector、输入fault address、指定用户instruction地址和重复WAIT记录。
  同Kernel正常0／坏首项PF vector预期203／exact203分别PASS／FAIL／PASS；实际child payload与case table不变。
  `output/user-fault-external/bundle-pair.json`绑定原始serial及输入摘要；GCC Debug／TCG／SMP1、dirty tree、
  工具closure PARTIAL，Python545项中24跳过、其余通过。坏203在首项退出，不独立负证UD/GP或后续检查。
  `deleg_ee3ac621`定向复审核实真实异常路径、公开WAIT oracle及旧公共断言对应，无阻断，限定公共子片已闭。
  旧加载器附带的seal/protect、unmap/remap、私有DEAD等待及deferred reclaim/page基线覆盖未由本片替代，
  对应common wrapper/嵌入暂留；未以WAIT或close证明最终回收。

- Quota filler逐个close公共增量已补入`cap_quota_move.c`：关闭原六个memory filler后，
  从保留DUPLICATE的process seed重填六项，再确认`EDQUOT`并逐个close第二轮六项；不推断object或页回收。
  `output/cap-quota-close-external/bundle-pair.json`绑定同Kernel正常0／坏首次重填接受分支181／exact181的PASS/FAIL/PASS，
  并保存原167证人回归；GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL，Python544项中24跳过、其余通过。
  `deleg_7dfbd28e`定向复审核实两轮LIFO、rights、额度恢复和181证人，无阻断；父context重核source/bundle/serial
  摘要与配对Kernel后关闭限定公共增量。该历史快照未在target使用MOVE返回handle，旧整体smoke及内部回收命题仍保留。

- Thread创建请求framing公共检查已补入`thread_lifecycle.c`：短size返回`EINVAL`、未知epoch返回`EABIEPOCH`、
  未知flags返回`EINVAL`，恢复有效请求后继续执行原lifecycle。未改Kernel或ABI契约。
  `output/thread-request-external/bundle-pair.json`绑定同Kernel正常0／坏短size拒绝预期197／exact197的PASS/FAIL/PASS，
  并保存原151证人的回归；坏197仅改变短size返回比较，不独立负证后续epoch/flags。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；Python543项中24跳过、其余通过。
  原lifecycle复审绑定其历史bundle；本次framing增量不外推为新的远端安全点或回收证明。

- 满额同domain MOVE公共接线已接外置`cap_quota_move.c`：创建cap-entry quota为8的小domain，
  其中client真实运行复制并seal的RX payload，两个seed加六个duplicate达到额度，后续duplicate返回`EDQUOT`；
  同domain MOVE仍成功、源handle返回`ESTALE`，再次从有效filler duplicate仍被`EDQUOT`拒绝。
  root通过公开PROCESS_WAIT接收child正常退出记录，未把父进程handle当作child authority。
  同Kernel正常0／坏MOVE接受分支167／exact167分别PASS／FAIL／PASS；Python542项中24跳过、其余通过。
  GCC Debug／TCG／SMP1、dirty tree、工具closure PARTIAL；`deleg_896b6ea6`定向复审核实同domain满额计账、
  child执行链及167证人，无阻断；父context重核source/bundle/serial摘要与配对Kernel后关闭限定公共子片。
  旧smoke的寄存器、其它跨进程语义及最终回收仍保留，不关闭整体case或integration cutover。

- Thread双token暂停/恢复及安全点terminate公共接线已接外置`thread_lifecycle.c`：
  两token下START及第一次RESUME后仍SUSPENDED且worker未运行，重复消费token返回`ESTALE`，
  最后RESUME后实际观测worker运行与初始参数，再TERMINATE并有界等待公开EXITED，最后close。
  同Kernel正常0／坏首次RESUME后状态预期151／exact151分别PASS／FAIL／PASS；
  `output/thread-lifecycle-external/bundle-pair.json`绑定GCC Debug、TCG、SMP1、dirty tree，工具closure PARTIAL。
  Python541项中24跳过、其余通过；`deleg_6ab5a786`定向复审核实栈/entry、双token状态及151证人，
  无阻断，限定公共接线子片已闭合；SMP1未验证远端运行线程的安全点/IPI协议。
  使用同进程worker；未替代旧smoke的跨进程映射、quota、寄存器或最终回收，EXITED不作为栈可复用证明。

- Capability duplicate/derive/move公共接线已接外置`cap_transfer.c`：检查rights不能放大，
  跨进程map/derive成功且源authority保留，MOVE成功后原handle返回`ESTALE`。
  同Kernel正常0／坏源handle预期147／exact147分别PASS／FAIL／PASS；外置GCC Debug、TCG、SMP1，
  Python540项中24跳过、其余通过，工具closure PARTIAL；`deleg_efecfe93`定向复审核实权限衰减、
  五参数接线及147独立证人，无阻断，限定公共接线子片已闭合。
  该历史接线快照未执行目标进程验收handle使用；新增target消费以上述`cap-transfer-use-external`归档为准，
  满额MOVE及最终回收仍按各自独立证据范围保留。

- 旧smoke的RAM memory公共断言已接外置`memory_object.c`：create/map/protect/seal，
  seal后拒绝恢复WRITE，unmap后拒绝RW重映射、允许R重映射并保持实际写入的首尾数据，最后unmap/close。
  同Kernel正常0／坏PROTECT拒绝预期137／exact137分别PASS／FAIL／PASS，原始serial及输入摘要已核验；
  外置GCC Debug、TCG、SMP1，Python539项中24跳过、其余通过，工具closure PARTIAL。
  `deleg_aa6975c8`定向复审核实四参数SEAL接线及137独立证人，无新阻断，公共接线子片已闭合；
  旧整体smoke及跨进程、寄存器、回收覆盖保留。
  坏例只独立证伪seal后PROTECT返回码，不独立负证后续重映射或close，不证明最终页回收。

- Process退出后INSPECT的公共接线已接外置`process_inspect.c`：公开创建INERT对象、终止并wait，
  检查EXITED记录的identity/cookie，确认再次TERMINATE返回`EOBJCLOSED`且inspect记录不变。
  同Kernel正常0／坏状态预期134／exact134分别PASS／FAIL／PASS；外置仅GCC Debug、TCG、SMP1。
  已补再次TERMINATE拒绝的独立0／135／135三证人，正常bundle及Kernel与原归档一致；
  坏例只改变拒绝码比较，不独立证伪后续inspect记录保持。
  `deleg_ef2a9037`指出WAIT退出记录cookie检查缺口，ACCEPTED并已补断言和独立0／100／100证人；
  修复后134及135证人回归通过，`deleg_731715b0`定向复审核实修复且无新阻断，公共接线子片已闭合。
  旧活动operation及最终页回收检查完整保留。

- `endpoint.phase3_nonblocking`已迁外置test init，每次执行MOVE attachment及纯inline两种公共ABI路径；
  旧guest/wrapper/catalog/incbin和专用domain选择已退役，同Kernel三证人及内部active SMP2回归通过。
  Blocking、owner-exit和故障注入保留；外置仅GCC Debug、TCG、SMP1，不检查最终页回收。
  归档摘要及原始serial已重核，`deleg_607fde10`独立定向复审无阻断，公共断言迁移子片已闭合。

- Call/Completion公共ABI已接外置test init，失败重试、跨页receive及reply/timeout/cancel结果经同Kernel三证人核实；
  旧内部caller回收和exactly-once测试仍保留，未完成完整case退役。外置仅GCC Debug、TCG、SMP1。
  当前fixture重新编译的输入与归档一致，原始serial及artifact摘要已重核；`deleg_ee4bc89f`定向复审无阻断，公共接线子片已闭合。

- Waitset Endpoint+Process公共就绪结果已迁外置test init，输入由公开syscall建立，旧ABI guest/wrapper已退役；
  同Kernel三证人及内部SMP2回归通过，独立复审无阻断，公共ABI子片已闭合。外置不检查caller最终页回收；五项内部机制测试保留。

- Waitset公共超时断言已接外置test init并经同Kernel三证人及独立复审核实；
  内部超时case仍保留等待对象和页回收检查，尚未完成该case退役。外置仅GCC Debug、TCG、SMP1。

- `common.common_abi`已迁到外置test init，时钟和process inspect公共检查经同Kernel三证人及独立复审闭合。
  ACTIVE状态在self上检查，指定cookie在公开创建的INERT child上检查；内部故障测试保留。
  外置覆盖GCC Debug、TCG、SMP1；整体integration cutover仍未完成。

- Endpoint WAIT的expired/future/receive-retry公共断言已接外置`endpoint_wait.c`，
  同Kernel正常0／坏预期113／exact113分别PASS／FAIL／PASS；`deleg_8b8003bc`定向复审无阻断，公共接线子片已闭合。
  旧`endpoint_blocking`及guest保留，外置不替代waiter发布、owner-death与最终回收检查。

- Endpoint receive/send wake已接外置`endpoint_wake.c`，通过公开worker构造及waiter snapshot组织唤醒；
  同Kernel正常0／坏payload预期121／exact121分别PASS／FAIL／PASS；`deleg_b3799517`定向复审无阻断，公共接线子片已闭合。
  外置GCC Debug、TCG、SMP1及SMP2；旧内部wrapper/guest保留，最终页回收不由外置root终态证明。

- 同一`endpoint_wake.c`已补公开cancel/shutdown，每次执行四项，并在预算内观测异步source waiter清空；
  同Kernel正常0／坏取消预期125／exact125分别PASS／FAIL／PASS，旧payload121证人回归通过。
  已补外置SMP2两组三证人，bundle、Kernel与closure identity同对应SMP1归档；
  `output/endpoint-wake-smp2/bundle-pair.json`绑定原始serial及实际TCG/SMP2 receipt，不单证跨CPU唤醒或迁移。
  `deleg_bf15841e`定向复审无阻断，cancel/shutdown公共接线子片已闭合；复审证据范围为SMP1。
  shutdown已补SMP1独立0／126／126三证人，正常bundle与已复审输入一致；坏例仅证伪关闭返回码比较。
  旧owner-death和回收检查保留，整体integration cutover未关闭。

- Endpoint owner-death已接外置`endpoint_owner.c`：公开终止所绑定的INERT owner，唤醒已登记receiver；
  检查`EOBJCLOSED`、DEAD、owner-death及关闭标志，独立观测waiter清空。同Kernel0／127／127三证人通过。
  外置GCC Debug／TCG／SMP1，`deleg_1d685cee`定向复审无阻断，INERT owner终止唤醒公共子片已闭合；
  坏例只独立证伪返回码比较，旧last-thread退出及最终回收检查保留。

- `thread.thread_context`已迁到外置test init，通过公开`THREAD_CREATE`设置初始参数和FS base，
  检查yield前后TLS；独立复审及同Kernel正常0／坏预期91／exact91证人完成，第三片已闭合。
  七项内部thread机制测试保留；外置覆盖GCC Debug、TCG、SMP1及SMP2。
  SMP2三证人同Kernel，bundle摘要与SMP1归档逐项一致，结果仍为PASS/0、FAIL/91、PASS/91；
  `output/thread-context-smp2/bundle-pair.json`记录原始serial、receipt与artifact的摘要和路径。
  此拓扑运行不单独证明线程发生过跨CPU迁移，整体integration cutover仍未完成。

- `futex.futex_abi`已迁到外置test init；13项公共断言经同Kernel正常/坏bundle验证及独立复审闭合，
  内部FIFO/remap/isolation/death覆盖保留。外置运行范围为GCC Debug、TCG、SMP1，不提升为整体integration迁移完成。

- Construction token 的成功 exit claim 已转交现有 exit completion，锁外先清槽再 last-put；
  target 真 create/bind 回归与 host 四配置通过；`deleg_7072da2f`的 ownership/锁序独立复审无阻断，局部修复已闭合。
- `process.process_wait` 公共 ABI 首片已迁到外置 `user/integration/root_bundle/process_wait.c`：
  同一 VT-d EFI 正常 bundle 退出0、故意仅 status 期望73改74的 bundle 退出107，host Gate分别PASS/FAIL。
  旧 guest/wrapper/catalog/loader/incbin 分支退役，内部 inert/dead/wait-operation 覆盖保留；
  公共断言、退役入口及成对证据经`deleg_7072da2f`独立复审核实，首片已闭合。
  这不是全 integration cutover、完整 closure 或 clean milestone。精确证据见 `current_todo.md`本片登记。

- Internal `wait_operation`是当前正式等待的统一机制：operation独立分配、引用计数并由quota记账；terminal result与detail共享唯一提交，
  participant settlement、scheduler association和最终释放使用deferred reaper，IRQ或持锁路径不执行last-reference free。
- Process Wait、Endpoint blocking send/receive、Device receipt/control/IRQ wait和private Futex均已迁入该机制；旧scheduler formal-wait
  generation/cleanup surface已删除。Waitset和Call/Completion建立在相同生命周期与终态规则上。
- Endpoint attachment使用capability-owned opaque escrow；MOVE/COPY、target reservation、receive retry和cleanup不保存caller或transport
  私有指针。Waitset输出使用单次multi-range stabilization，当前只是mapping mutation gate，不是page pin或跨段原子事务。
- Address space使用`ACTIVE -> DRAINING -> QUIESCENT -> DEAD`生命周期；CPU residency和页表操作共同持有active reference，最后引用由
  process reaper接管。远端页表更新在释放page-table page前等待TLB shootdown完成。

### Spawn、Registry与用户态服务

- Spawn到Supervisor runtime的包内契约身份绑定已实现，identity携带API/Registry epochs、issuer、软件包摘要、目标process identity和
  supervisor incarnation；迟到或失配结果进入orphan reconcile并fail closed。
- Registry actor enrollment、provider publication和publish transaction绑定同一有效契约身份；publish commit重新核对当前enrollment，
  过期或不匹配时撤销准备状态。Provider死亡和unenroll继续关闭publication、watch和endpoint关系。
- Production init使用Waitset驱动provider Endpoint和Process lifecycle。device-acceptance userspace 设备 lane 已删除
  （`doc/roadmap/com2-cutover.md`），COM2 的用户态消费者只剩 ones 侧的 grant/PUBLISH 路径。
- Registry watch/overflow/rescan core已存在，但production ready smoke尚未实际发送`WATCH_CREATE`/`RESCAN`；Supervisor仍以nonblocking
  `PROCESS_WAIT` poll推进部分lifecycle并管理有界cleanup debt。
- `VTD_DENY_ALL_ACTIVATION=1` production bootstrap已消费外置sealed bundle索引并实际启动root；
  `production-unisolated`（`EXTERNAL_ROOT=1`、`VTD_DENY_ALL_ACTIVATION=0`）已实现未隔离启动：EFI经LoadFile2捕获bundle，
  `root_bundle_import_source()`按KARCH-015显式登记`TRUSTED_UNISOLATED` TCB DMA路径后启动root（不声称隔离/不声称source对DMA不可写）；
  QEMU `production-unisolated-smoke` PASS（root-main-thread-exit、main_status=0、started_cpu_coverage=proven、stop_status=complete），真机未验。
  generic production lane（`EXTERNAL_ROOT=0`）无external root交付路径，仍在bootstrap入口fail closed（`stage=source-isolation`、`-ENOTSUP`），
  早于create_root，不建立半成品root/process/thread。embedded root便利路径与root派生generated布局输入已从Kernel构建删除，
  `container.S`只保留Kernel-owned AP trampoline（integration fixture保留）；全部production lane的bundle（root.bnd）作为独立artifact交付。
  GCC Debug实际重建root布局、普通member及bundle-only config均保持Kernel ELF/EFI与closure identity不变、bundle摘要变化；定向fresh复审`deleg_045bd0a8`确认P2-1/2/4/5在受限scope闭合。
  复审五项P2均ACCEPTED：bundle namespace、assembly双depfile、真实build owner及release closure引用已补实际反例。
  Clang Debug/Release定向构建与独立manifest、发布checker及合法member mutation/恢复另有`final-*`证据。
  工具provenance当前明确`PARTIAL`（runtime library/dynamic import、非compiler shell/build工具及完整执行观测未闭合），不宣称完整Kernel closure；详见R5c登记。
  Storage bundle、userspace firmware/device manager和VFS链路未闭合。
- 当前production/test尚未统一Root Bundle启动链路；integration仍使用独立manifest/runtime payload及embedded test
  closure。VT-d production的Kernel Closure Manifest由`scripts/kernel-closure.py`单独产生，BuildResult引用该记录；
  混合source/license closure仍只用于whole-build诊断，不是Kernel identity。generic/integration不据此声称闭包验收。

### Device、PCI与VT-d

- Experimental Device epoch 2在epoch 1基础上增加`DEVICE_LOCATOR`（type 19）与内核派生的identity/generation/incarnation；claim绑定`(locator, incarnation)`。当前只启用`LEGACY_IO`发布，PCI locator发布的配置空间复核适配器尚未接入。实现Catalog/Scan/View、Proposal/Receipt、atomic claim commit及typed PIO/MMIO/IRQ authority；Device V1实现、
  synthetic payload和专属回归lane已退役。
- PCI当前只执行一次boot枚举。Topology使用`location + generation + incarnation` occupant identity、owned snapshot和值身份关系；并发rescan、
  hotplug、generation发布锁和runtime resource generation尚未实现。
- VT-d Stage 1A deny-all production happy path已闭合：DMAR proof、requester归属、blocked tables、fault MSI基础路径、root install、global
  context/IOTLB invalidation和translation enable/readback已接入独立production artifact。
- VT-d Stage 1B 的 `FSTS/FRI/PPF/PFO` 稳定drain、unmask 后 `FECTL.IM/IP` bounded wait 及 readiness 阶段 assigned vector 的 APIC IRR/ISR quiescent wait 已实现，并通过 host 单测及 QEMU production smoke；
  dispatcher 已增加 per-vector EOI generation 观测（`intr_eoi_generation`）。新增 `integration-vtd-fault` / `vtd-fault-only` 集成 lane，用 QEMU 次级 `ich9-ahci` 触发真实 DMA translation fault：注入前校验 `PxCMD.ST/PxCI/PxSACT` 并保持 Bus Master 关闭，触发后完成 `PxCMD.ST=0` / `GHC.HR` bounded reset / idle readback / Bus Master disable readback / UC status readback，再以 unmasked 状态验证 handler 排空、EOI generation 递增、`FECTL.PENDING=0` 与 APIC IRR/ISR quiescent，随后 mask/readback、final drain、unmask wait_quiet；同一 vector 上连续两个 epoch 均验证每 epoch 至少一条匹配 RID/access/IOVA 的 fault、所有额外 record 同 requester 可解释、两次独立 delivery 与最终 50 ms bounded quiet window（PPF/PFO=0 且无 late record）。fault epoch identity 由 fault runtime 的 `log.current_epoch` 拥有，生产 `unmask` 仅在 `FECTL.MASKED=1/PENDING=0` 的静默状态推进 epoch（handoff 线性化点），每条 fault record 记录所属 epoch，readiness/activation receipt 记录每 unit 的 `fault_epoch`；QEMU 两个 epoch 分别记录为 epoch 1/2，receipt epoch=1。QEMU 9.2.1 PASS，页基线 289/289（AHCI BAR 的 UC 重映射在 runner 页基线前完成）。该 lane 仍不等于真机VT-d/IRQ证明。
  Stage 1B 的 production fault-handler fatal sink 已由独立 `qemu-integration-vtd-fault-fatal` /
  `vtd-fault-fatal-only` lane 验收：连续注入真实次级 AHCI DMA fault，直到一次 drain 尝试越过
  64-slot 软件 fault log 容量（该 fault 的后续 `vtd_fault_log_append()` 返回 `-ENOSPC`），
  production `vtd_fault_handler()` 调用 `vtd_activation_claim_fatal()` 并走 noreturn panic；QEMU 9.2.1 / TCG / SMP1 为
  `controlled-fatal-pass`（QEMU status 7，panic `vtd: fault drain failed unit=0 error=-28`，
  panic symbol 为 `vtd_fault_handler`，`vtd.c:1749`），启动 receipt 保持 `state=active` /
  `quarantine=0`。host 单测仍覆盖 fatal receipt 的 `first_error`/`quarantine_required`/`FATAL_STOP`
  不可重开；该 lane 仍不等于真机 VT-d/IRQ 证明。
  Stage 1B 已闭合；xHCI USB HID 最小 DMA/IRQ profile 已 `CONFIRMED`。QEMU `xhci-probe-only`
  lane 允许对虚拟 `qemu-xhci` 执行真实虚拟 DMA、Bus Master 和 MSI-X 路由验证（仍为 test-only
  probe，不是 production driver）；真机 hardware effect、公共 DMA/IOVA syscall 或 userspace DMA
  claim 仍未开放。无硬件路径、不占公共 ABI 的 host-only 状态机候选和契约细化不受限制。
- 纯 host DMA 状态机切片已推进到撤销顺序：`dma_iova`、`dma_domain`、`dma_object` 与 `dma_revoke`
  覆盖固定 teardown 顺序、逐步 backend 失败注入、quarantine 保留 pins/mapping 和不可重开；`device_irq_route`
  增加显式 `mask → uninstall` 撤销入口及失败顺序测试。均未接硬件、production 控制流或公共 ABI。
- typed DMA mapping token 的 host-only 候选已加入：`dma_mapping_token_bind/validate/invalidate`
  绑定 domain、requester、DMA object identity、IOVA mapping、direction 和 owner generation；
  `dma_iova_mapping_t.binding_identity` 使 unmap/remap 后的旧 token 不能仅凭相同 IOVA 继续生效。
  direction 必须被 object pin 权限覆盖，requester 消失、mapping 丢失、object identity/generation
  变化、quarantine 或 release 均 fail closed。未接硬件、production 控制流或公共 ABI。
- Production VT-d deny-all 激活前新增 kernel endpoint Bus Master quiesce（`pci_quiesce_endpoints_before_vtd`）：MCFG 枚举、跳过 bridge/class 0x06、endpoint clear BME + readback，失败 panic；契约见 `doc/roadmap/boot-pci-quiesce.md`。真机实测 iGPU 显示引擎无视 BME，单靠 quiesce 仍会产生 fault；随后加入 boot 期 RMRR-preserve allowing domain（`doc/roadmap/boot-rmrr-preserve.md`），按 DMAR RMRR scope 为每个 requester 合并映射其 RMRR ranges（不按 class/BDF 手工白名单），lease 认领时替换其 boot context。
- 单 PCI function 窄 `device_lease` 公共 ABI 已加入（area `0x0f`，6 个 operation）：
  production root 用 `OPEN(bdf)` 取得 lease，建立 VT-d allowing domain 和最多 80 个 4 KiB
  DMA role（返回 memory cap + low 4 GiB IOVA），通过 `ALLOW → MSIX_ROUTE → 现有
  resource grant BAR0 MMIO → ARM` 安装 MSI-X entry0；无 MSI-X capability 时回退到
  单 vector MSI（写入/回读 address/data，ARM 时置 Enable），开启 Bus Master 并 unmask；
  `REVOKE` 按 mask → unregister/quiescent → route revoke → MSI-X disable → Bus Master
  off → block/detach → unmap → destroy 收尾。契约见 `doc/roadmap/device-lease.md`。
- 原生 igfx 驱动（`ones/drivers/igfx/src/gen9/igfx_gen9_display.c`）现在在
  `igfx_gen9_display_open()` 内直接持有 device_lease：OPEN/ALLOW/ARM 建立
  并接管 iGPU VT-d domain，RMRR 40 MiB identity-map 覆盖其 surface 物理页；
  allow 成功后 boot preserve entry 退休并释放表页。真机默认 igfx-probe 日志
  `probe: igfx domain lease=257`，完整 probe 退出状态 0，无 VT-d fault。
- 真机（Intel Q270 xHCI `8086:a2af`，无 MSI-X、仅 MSI；34 个 scratchpad 页）曾在
  临时 iGPU pass-through / RMRR-bypass 诊断内核下完成 xhci-monitor：枚举键盘/鼠标，
  经单 vector MSI 中断收到 `kbdstate`、`mousestate`、滚轮和按键事件。该临时绕过已从
  生产树移除；随后 boot 期 RMRR-preserve（`doc/roadmap/boot-rmrr-preserve.md`）与
  device_lease 自身 RMRR 映射进入生产树，clean fail-closed 真机启动成功 activation 并
  进入 root xHCI monitor（本轮键鼠未接，monitor scan 后 `fail 160`；无 iGPU fault panic）；维护者已确认真机屏幕仍点亮。
- ones 侧 `xhci-probe` 已作为首个真实 userspace consumer 接入该 lease：从 FWMW/ECAM
  找 `qemu-xhci`，消费 10 个 DMA role，加载现有 `drivers/xhci` 控制器完成 reset、
  port/slot/Address Device、HID descriptor 枚举、EP1 boot keyboard report。QEMU
  TCG/SMP1 实测 `com2.log` 记录 `enumerated slot=1 proto=1`、`press usage=04 char='a'`、
  `release usage=04`、`PASS usage=04`；这是 QEMU 虚拟设备上的真实 userspace 路径，
  不是 host 夹具或真机结果。HID report 转换已收在 `ones/drivers/hid/src/boot_keyboard.c`，
  但尚未接入 input broker/终端消费者。
- xHCI QEMU probe lane 已实际使用 QEMU `qemu-xhci` 完成一次 controller reset、command/event ring
  和 No-Op Command：10 个 4 KiB role 页经 `vtd_allowing_domain` allowing 映射，MSI-X entry0
  masked 安装/回读后开启 Bus Master 再 unmask；实际收到 Command Completion event
  `type=33 code=1 trb=0x100000` 和 MSI-X 向量中断 `irq=1`，随后按 mask → unregister → route
  revoke → MSI-X disable → Bus Master off → controller stop → domain block/detach → unmap 顺序
  撤销，页基线恢复。该证据仅属于 test-only QEMU probe lane，不是 ones userspace driver、
  public DMA/IOVA authority 或真机证据；HID slot/EP 枚举尚未在该 QEMU lane 执行。
- xHCI profile 的 host-only 夹具已加入：`xhci_profile_test` 覆盖 10 个核心 4 KiB DMA role 的低 4 GiB
  IOVA、方向、非重叠、单页 pin/unpin 和 scratchpad 上限（≤16）；`device_irq_route_msix` host 状态机
  覆盖 install-masked、unmask、mask、revoke 的 address/data/mask readback 校验及失败注入，revoke
  在 mask/readback 失败时不调用 uninstall。两者均未接 PCI/硬件/production 控制流或公共 ABI。
- `dma_domain_revoke` 已补同一 domain 的全量多 object/mapping teardown 候选：先按固定顺序执行一次
  hardware 步骤（含可选 MSI-X mask 回调），IOTLB 完成后统一 unmap 全部 mapping 再 unpin 全部
  object；hardware 步骤/只读 mask 失败保留全部 pins/mapping 并 quarantine，unmap/unpin 阶段失败也
  不发布 `RELEASED`。xHCI profile 夹具使用真实 `device_irq_route_msix` 作为 mask 步骤，覆盖正常
  teardown、5 个 hardware 注入点、MSI-X mask 写失败和 unpin 阶段失败。
- VT-d allowing-domain 第二级页表 host-only 候选已加入：`vtd_allowing.c` 支持 3-level/39-bit 和
  4-level/48-bit legacy 第二级表、4 KiB leaf 的 direction→R/W 权限映射、未映射/重复/畸形条目
  拒绝、逐级页表分配失败回滚、unmap 只清 leaf，以及 allowing domain context entry 编码；表页
  分配、HAW 物理地址上限和 domain id 排除 blocked/0/越界均有负例。只构造/查询内存页表，不改
  production activation 的 root/context、不写 IOMMU 寄存器，也不发布公共 ABI；host-unittest
  到 70/70。
- 独立复审发现并修复 VT-d allowing 表页所有权缺陷：表页记录 level，非叶条目目标必须是预期
  下一层，leaf 映射拒绝命中任一 table page；补了 root/祖先自引用、table-page leaf、4-level
  逐级分配失败、非法 allocator 和畸形 leaf 负例。xHCI profile 按复审补齐 claim 前置、
  pinned/map→attach→allowing→Bus Master→控制器命令顺序、handler quiescence/route
  uninstall-drain、QEMU `intel-iommu` 参数、DCBAA/scratchpad 和 BAR surface 约束，并冻结为
  `CONFIRMED`（2027-01-01）；xhci host 夹具补 scratchpad 角色集合和 profile 级部分失败回滚。
- VT-d allowing-domain host-only 生命周期状态机已加入（`vtd_allowing_domain.c`）：per-unit 单调
  domain id pool（不复用、耗尽 fail closed）、requester 跨 domain 排他归属、attach/detach、map 仅限
  `CREATED` 且 attach 前完成、`publish_table → install_context → invalidate_context → invalidate_iotlb`
  的 allowing 顺序、`block_context → context → IOTLB` 的 block 顺序，以及全部状态变更的
  `owner_generation` 校验。复审后修正：allow 部分 install/invalid 失败对所有 attempted requester
  执行 cleanup（全部成功回 `ATTACHED`，cleanup 失败才 `QUARANTINED`），block 即使某个 requester 失败也
  继续其余 requester 和 invalidations，quarantine 记录 `receipt`（失败步骤、attempted/installed/
  blocked/cleanup-failed mask、invalidate 完成标志）；非 `RELEASED` 对象拒绝 re-init，backend 回调携带
  domain id 用于旧 owner/readback 校验，plan 校验 legacy/topology generation。host 测试覆盖单/多
  requester、coherent/noncoherent、domain id/requester 归属、re-init、publish/install/context/IOTLB/
  block 失败注入与 cleanup 成败、quarantine 拒绝释放和参数边界；该切片 host-unittest 到 71/71。候选 runtime
  契约已写入 `doc/implementation/vtd-allowing-domain.md`（PROPOSED），尚未接 production backend 或硬件。
- VT-d allowing runtime backend 适配层已加入（`vtd_allowing_runtime.c`）：read/write/blocked
 context、旧 domain owner 与 readback 校验、表页 writeback、context/IOTLB invalidation 编排，
 并接入 host 状态机完成 allow/block 正反例和 cleanup 注入；`vtd.c` 实现 production ops
 （activation `ACTIVE` + `GSTS.TES=1`、activation storage context page 写入与非 coherent
 writeback、既有 ICC/IOTLB 寄存器 invalidation）和 `vtd_runtime_allowing_runtime_init`。
 host-unittest 到 72/72；production ops 已由 QEMU xHCI probe lane 的
 `xhci_vtd_allowing_attach` 以 Bus Master off 执行一次 blocked→allowing→blocked（publish/
 context_invalidated/iotlb_invalidated 为真）；尚未证明真实设备 DMA 或公共 ABI。
- xHCI QEMU probe lane 已加入（`xhci-probe-only` / `qemu-integration-xhci-probe`）：QEMU 9.2.1
  `q35` + TCG + SMP1 + 显式 `qemu-xhci` + `intel-iommu`，lane 使用 `X-PciMmio64Mb=0` 避免
  OVMF/Zero 启动路径访问高于 4 GiB 的 64-bit BAR 时 fault。host 侧 `xhci_probe.c` 在 prepare
  阶段校验唯一 `1b36:000d` / class `0c/03/30`、BAR0 64-bit 16 KiB UC 映射、capability 读回
  （caplength/version/HCSPARAMS1/HCCPARAMS1/DBOFF/RTSOFF）并保持 Bus Master 关闭；测试验证
  VT-d `ACTIVE` + requester audit 唯一 DRHD/topology generation、`GSTS.TES` 和 BAR0 读回。
  QEMU debug lane PASS；新增 `xhci_pci_msix_capability` 复用通用 PCI MSI-X
  capability/table helper：QEMU 实测 cap=0x90、control=0xf、size=16、table BIR0
  offset=0x3000、PBA BIR0 offset=0x3800，entry0 masked readback 与原始 entry 恢复
  通过；尚未执行 controller reset、rings/DCBAA/ERST 或 HID。
- `vtd_requester_audit()` 修复 boot 未预先枚举 PCI 时直接返回 `-ENODEV` 的路径：在持有审计锁时
  先做一次有界 MCFG 枚举再取 target/bridge 事实，xHCI probe 在 QEMU 中验证 `final ret=0`。
- VT-d allowing-domain attach 已支持 A2 deferred requester audit：启动 plan 在
  `dmar_runtime_prepare()` 中以 `requester_audit_deferred=true`、`requester_count=0` 构建；
  `vtd_allowing_domain_attach(domain, requester_id, const vtd_requester_audit_t *audit,
  owner_generation)` 在 deferred plan 下校验调用者提供的 audit 的 topology_generation/unit/
  requester_id/function.location，非 deferred plan 仍要求 audit 为 NULL；pool 的 requester
  归属改为 per-unit requester_id 槽。host 正反例覆盖缺 audit、generation/unit/segment/
  requester_id/location 不符、跨域排他、槽耗尽、非 deferred 拒 audit 和 plan 混用，72/72。
  QEMU xHCI probe lane 已加入 `xhci_vtd_allowing_attach`：用 `vtd_requester_audit()` 结果
  attach xHCI requester，执行 blocked→allowing→blocked，receipt 显示 publish/context/iotlb
  invalidation 完成，Bus Master 全程保持 0；真实设备 DMA 仍未开启。
- 通用 PCI MSI-X route helper 已加入：`device_irq_route_msix_pci.c` 解析 capability chain、
  记录 table/PBA BIR/offset、验证 allowed BIR 与 BAR 范围，并提供 entry read/write 和
  MSI-X enable readback；host 测试覆盖缺失/成环/未对齐/BIR 不符/越界/entry 保留位/写失败/
  enable readback。QEMU xHCI lane 已验证上述 MSI-X capability 与 masked entry readback/
  restore，但不等于设备已经 unmask 或注册 handler。host-unittest 73/73。
- xHCI controller reset、rings/DCBAA/ERST、slot/EP 与 HID 解析归 ones userspace driver：
  `ones/drivers/xhci/src/xhci_controller.c` 已有纯逻辑 host core（注入 MMIO/时钟/DMA 页，
  不碰 syscall 和硬件），覆盖 bounded reset/program/start/stop、No-Op command/event ring、
  link/cycle wrap、scratchpad 角色集合和错误路径；尚未接真实 BAR/DMA/IRQ，也尚未在 guest
  执行。
- Hardware IRQ unregister后的vector和entry在本次启动内永久quarantine；只有从未安装route的reservation可取消。当前有界压力轮数受该
  安全预算约束，尚无certified reclaim。

### 启动、内存与分页

- Early direct map只映射firmware实际present页；完整同属性2 MiB范围使用PMD，部分范围使用4 KiB PTE，物理洞保持not-present。
- Early page-table projection累积ancestor/leaf NX，从firmware 4 KiB/2 MiB/1 GiB source leaf收集PAT selector，并在重建4 KiB/2 MiB
  leaf时转换；运行期大页拆分尚未保持selector。当前entry helper只按`MAXPHYADDR`验证地址部分，不是level-aware
  reserved/software-bit validator；精确允许/拒绝策略仍未裁决。
- EFI在projection前要求`IA32_PAT == X86_PAT_STANDARD`，切换CR3后kernel只复核、不重写；不满足时fail-stop。Region容量溢出被拒绝。
- AP trampoline在第一次普通C调用前建立CR0/CR4、x87/MXCSR和terminal early IDT；共享低页在全部AP ready前保持RWX，之后收紧为RX并
  对所有started CPU失效identity/direct-map alias。
- EFI relocator有界扫描dynamic/RELA表，验证source和destination均位于loaded image，并与Loaded Image protocol的base/size交叉检查。
- EFI `.bss` 已从 `.data` 拆为独立虚拟段（原虚拟地址位置不变，`__image_link_end` 仍覆盖；objcopy 转换列表包含 `.bss`）；
  UEFI/EDK2 LoadImage 按 PE/COFF `VirtualSize > SizeOfRawData` 语义清零，production-unisolated `zero.efi`
  从 1,287,201 B 降到 484,897 B（`.bss` VirtualSize=0xc3c90、raw size=0）；QEMU
  `production-unisolated-smoke` 与 `qemu-integration-xhci-probe` PASS，真机未复测。

### 诊断与production完成

- Root main终态最小切片已完成并经fresh定向复审闭合（`deleg_69cec2e2`，父context采纳）：actual EXITED、本地IF=0、现有界NMI attempt、
  envelope/boot/唯一root scalar primary；process-wide typed来源独立于发起线程，primary只复制此刻已有事实。
  四项`ACCEPTED` finding均核实闭合，显式main PROCESS_EXIT补primary的finding维持`REJECTED`；处置与证据见`current_todo.md`。
  新facts Gate不证明全机stop或业务PASS；coverage unknown仍使全stop validator ERROR，不关闭整体R4/R5c、integration或clean milestone。
  旧VT-d ring/sidecar/messages运行态Gate明确挂起并退出active milestone，原conditions保留，不为它扩大termination披露。

- 正常kernel console和运行期COM1输出已删除；`printk`及受限`DEBUG_WRITE`只写bounded kernel ring。普通用户日志最终由userspace
  observability service负责。
- Fatal/terminal入口先提交本CPU最小capture，再由共同仲裁冻结唯一owner/reason/profile并停止目标CPU，随后按认证profile重新初始化COM1输出
  typed、versioned dump。Per-CPU capture、bounded UART、ring generation、QMP收尾、attempt identity、boot nonce、deadline NMI和strict
  receipt均已接入。
- Scaffold只接受`zero.dump.envelope.v1`的typed terminal分类：completion、fatal和diagnostic必须分别满足固定kind/reason及
  `trigger`或`entry/origin`组合；section validator要求唯一匹配primary section，`zero.dump.test.v1`严格绑定`test_result`与reason。
  Host condition source/parser/capture kind已统一为`terminal.dump`、`terminal-dump.v1`和`terminal_dump`，不保留旧名称入口。
- 当前integration completion/test result仍由terminal dump模块和对应host parser共同承载；按KARCH-010/012，userspace ABI semantic result与
  Kernel internal dump所需的schema owner、semantic-result owner、parser condition和verdict尚未分离。
- Production PASS只来自diagnostic intent之前的显式guest completion；deadline NMI只产生`architectural-nmi/origin=unknown`诊断证据，
  不能提升为guest PASS。
- 只剩 generic production 一个 artifact personality；`ZERO_PRODUCTION_DEVICE_ACCEPTANCE`、其注入 mask 与 device-acceptance profile 已从构建面删除。

### 构建、Scaffold与供应链

- Make负责日常构建和手动调试；Scaffold负责自动测试、QEMU生命周期、oracle、矩阵、release事务和证据。Repository checks、host tests、
  integration及production profiles均由Scaffold配置和catalog发现，不由文档固定数量。
- 当前工作树的`repository` profile声明18项；累计共11个窄checker已删除，其中包括`check-abi-namespace`及其影子ABI数据库。
  本轮删除的是capability escrow与active wait operation两个source-shape checker，没有replacement。Profile/registry exact-set单测仍在；
  owner header、`static_assert`、显式Codec、行为测试和review分别承担局部证据，不能视为对已删除checker全部claim的等价覆盖。
- QEMU lifecycle、typed channel、retention和atomic result publication尚未完全由`DebugSession`唯一拥有，仍有旧runner/helper过渡owner。
- Debug的runner正常退出而condition不匹配记为`condition-failure`；receipt保留与bulk现场保留分别展示，
  没有现场标记不再被推断成runner未创建目录。Gate verdict、超时和retention规则不变。
  Python563项中24跳过、其余通过；GCC Debug／TCG／SMP1、dirty工作树的同Kernel 0／267／267
  实跑分别PASS/FAIL/PASS。最新坏例DebugResult为`output/scaffold-results/debug/20261003T020804.765219Z-debug-1501447/manifest.json`。
- Integration harness按production module拆分suite，runner使用backend-neutral contract；QEMU `isa-debug-exit`只是当前completion backend，
  不代表simulator、hosted或真实硬件支持。
- Guest关键等待的absolute deadline尚未完成全量审计；global guest watchdog保持deferred，不能用于掩盖缺失的局部deadline。
- OVMF binary、receipt和license bundle均不在tracked Git闭包中。Manual Debug只消费显式提供的ignored workspace pathname；Prepare、固定Auto Debug
  profile和Release消费Prepare workspace中的exact CAS与sealed firmware/record fd，不从仓库回退输入。
- `scaffold.production-artifact-set.v1`当前只把OVMF记为typed execution input observation，不把它声明为Zero software artifact、发行成员或provenance
  证明。Release事务、完整System ArtifactSet及distribution manifest仍未闭合。
- Required `check-public-headers`已验证MIT exact allowlist、root notice投影、普通文件/祖先symlink和规范化realpath闭包；它仍从compiler basename选择ambient
  C++ driver，且subprocess未共享单一checker budget，当前PASS不能证明配对tool identity或timeout终态。
- Required `check-license-inventory`绑定当前index与精确path/license事实；现有license inventory、public header Gate和验证fixture不等于实际package/image的
  NOTICE、SBOM、Complete Corresponding Source、source bundle或release provenance。
- `scaffold.build-result.v1`当前只发布`PASS/FAIL`并使用`validations`字段，validation timeout折叠为`FAIL`；统一transaction result schema及
  typed `ERROR/TIMEOUT`仍是`build-test-framework.md`中的待确认候选。
- Zero已停止拥有仓内静态语义Analyzer、manual LLVM provisioning和相关测试；探索结果、真实提取`INCOMPLETE`及历史提交见
  `archive/semantic-analysis-exploration.md`。当前Repository source checker仍只证明各自声明的受限token、字符串或结构事实，不能外推为完整语义证明。外部Analyzer未来形成
  release后，Zero只可作为普通consumer另行提案；在确认artifact/input/result identity、失败终态和Gate owner前，不接入Scaffold、Prepare、BuildResult或required evidence。
- Prepare当前保留ordered local/HTTPS sources、per-resource OFD lock、atomic CAS、sealed firmware/record fd及consumer-private readonly snapshot；
  Archive transform、Python/toolenv、Clang toolchain和Git materialization仍未授权。

## 当前架构偏差

本节是当前实现相对已确认架构的唯一偏差登记。Architecture只定义目标和裁决；关闭动作由`current_todo.md`跟踪。

| ID | 当前偏差 | 目标与关闭条件 |
|---|---|---|
| `DEV-001` | 完整uACPI/AML仍在kernel-resident静态namespace中，当前只证明窄COM2 IRQ及冻结的GPE/Notify | 按`roadmap/device-graph.md`迁入独立userspace `firmware_service`；设备IRQ与SCI使用支持Waitset、overflow和exact ACK/rearm的`INTERRUPT_EVENT` |
| `DEV-002` | `src/kernel/device_graph/`已有core/pci/firmware/catalog/validate；core与provider已在编译期分离（`device_graph.h`不include任何provider头、`core.c`的依赖文件零provider头、core API只接收通用entity+facet）；未完成的是relation侧的provider-neutral化与owned typed fact storage的完整形态 | 建立模块目录、graph-side adapter和typed fact storage，按已冻结owner拆开依赖；文件分开本身不算关闭 |
| `DEV-003` | Kernel没有默认parent/child process lifetime scope；当前orphan reconcile只恢复显式Spawn transaction ownership | 实现父死子死及显式supervisor/service scope转移；普通应用child不得因parent退出而失去规范owner |
| `DEV-004` | Experimental Device仍公开Catalog/Scan/View、Proposal/Receipt等旧workflow object，替代graph projection/claim ABI尚未冻结和迁移 | 按KARCH-004/006/008及`roadmap/device-graph.md`建立provider-neutral projection和bounded claim；同步迁移全部consumer并删除旧对象/入口，不保留shim |
| `DEV-005` | `SYSCALL_DEBUG_WRITE`仍作为受限bootstrap/integration marker seam存在，userspace observability尚不能读取kernel ring | 冻结attenuated kernel-log-read ABI并启动observability service后，删除该syscall、authority、dispatcher和全部调用方 |
| `DEV-006` | Scaffold的QEMU生命周期、typed channel和result retention仍有旧runner/helper owner，尚未完全收拢到`DebugSession` | 迁移进程组、QMP、serial、stdout/stderr、cleanup和atomic publication；删除重复shell owner，不增加兼容入口 |
| `DEV-007` | 全部production lane已移除embedded/generated依赖并通过三类build mutation；generic/device-acceptance无隔离时在bootstrap入口fail closed；integration fixture仍为未迁移偏差；P2-1/2/4/5受限复审闭合，P2-3工具provenance为ACCEPTED/PARTIAL | 受限闭包证据见`output/r5c-closure-evidence/`、generic cutover证据见`output/r5c-generic-cutover-evidence/`；保持generic build/diagnostic支持，不自动强制VT-d。统一production/test与全DEV-007仍开放，后继组件使用普通public Kernel ABI |
| `DEV-008` | Guest integration profile集合同时镜像在C manifest/catalog与Python catalog/manifest parser中，尚无单一typed owner或生成闭包 | 冻结唯一target catalog owner，生成或严格派生C/Python consumer view并由repository check验证闭集、顺序和identity；`scaffold.toml`只拥有Scaffold transaction profile |

## 当前限制

- Memory object 不再是 128 页/512 KiB 硬上限：create 只分配对象结构，commit 按 extent
  分配数据页和 4 KiB metadata chunk；`MEMORY_OBJECT_MAX_PAGES` 只是 host fixture 容量。
  完整且对齐的 2 MiB extent 已映射为 PMD leaf，其余（小对象、碎片、partial range）回退 4K。
- Kernel 不再生成 ACPI snapshot：`acpi_snapshot` builder、2 MiB snapshot 对象和
  FWTB key/payload/生产路径已删除；construction ABI 为 epoch 4。
  root 的实际输入是 firmware ledger 建立的 `FIRMWARE_WINDOW`（type 29），以
  non-delegatable capability 安装，并经 `FWMW` 交付 handle/region_count/RSDP physical。
  window `DESCRIBE/MAP/UNMAP` syscall 已实现。ones root 已在 guest 中完成
  RSDP window 消费（T-FW-4a）和 uACPI OSL 接线（T-FW-4b）；uACPI
  `initialize/namespace_load` 在 QEMU 返回 0 并找到 `\_SB`，但 PCI/IO/IRQ
  均为无 effect 的 stub。
- TLB shootdown仍逐页、逐target同步；`paging_lock`使用保存并关闭本地中断的`irq_spinlock_t`，尚未进入ranked lockdep。
- `address_space_t`仍暴露PGD；resident mask、per-AS generation、range batching、PCID、CPU hotplug和动态kernel顶层传播尚未实现。
- 只支持四级分页并在boot早期拒绝`CR4.LA57`；未来LA57需要重新设计user/kernel root边界。
- Capability derivation仍使用全局锁；当前quota/depth保证有界，但不承诺大规模SMP或hard real-time。
- AHCI只执行boot-time IDENTIFY和teardown，不绑定设备、不提供块服务。
- Futex只支持private基础操作；shared、PI、robust、requeue和wake-op未开放。
- Deadline由100 Hz APIC timer驱动，保证不提前到期，但可能在下一tick才完成。
- 当前QEMU证据主要绑定q35、OVMF和对应TCG/KVM配置，不能外推为其他VMM、firmware或真实硬件结果。

## 验证边界

- 当前常用验证入口是`make`、`./scaffold debug-matrix host-unittest`、`./scaffold check repository`、
  `./scaffold debug-matrix topology`及focused production profiles。精确测试集合由当前Scaffold catalog解析。
- Typed terminal代码对应的提交前工作树执行Scaffold Python host suite取得508项PASS、24项条件性SKIP；
  `./scaffold debug-matrix host-unittest --output on-failure`覆盖GCC/Clang与Debug/Release并取得4/4 PASS。
- `make`、Clang Debug/Release integration Build和Python compileall在最近对应工作树上均PASS。本轮18项一致staged index已通过
  `git diff --cached --check`和`./scaffold check repository` 18/18；该结果不能证明幸存Checker等价覆盖已删除claim。
- Typed terminal端到端QEMU验证覆盖`qemu-integration-auto-prepare-offline`、`qemu-fatal-stop`、
  `production-efi-ready-smoke`、`production-init-fail-smoke`和`production-deadline-nmi-smoke`并取得PASS。
  这些结果只证明q35、OVMF和对应QEMU环境，不能外推为其他VMM、firmware或真实硬件结果。
- 针对primary错配及`test-pass`、`test-fail`、diagnostic超时窗口的回归测试已纳入host suite；production artifact隔离和typed decoder约束仍需
  由artifact检查及行为测试持续验证。
- Interactive Auto Debug离线Prepare路径已取得focused QEMU PASS。此后generic cutover把release步骤`production-ready-smoke`/`production-device-smoke`
  改名为`production-isolation-reject-smoke`/`production-isolation-reject-device-smoke`（从“gate生产ready”变为“按隔离拒绝合同拒绝”，步骤名显式写isolation-reject）；
  旧`--only production-ready-smoke`当时正确展开`production-acceptance-artifacts`并取得2/2 PASS，但按partial运行规则仍只能记为`PARTIAL_PASS`。
- Generic production EFI ready和VT-d deny-all Stage 1A已有本地QEMU证据；Stage 1B、DMA/AHCI数据面、非OVMF firmware和真实硬件均未由这些结果证明。
- Auto Prepare offline `qemu-integration`已在上述typed terminal代码对应工作树重跑并PASS；focused `qemu-active-device`仍只是一轮定向profile，
  certified vector reclaim尚未实现。
- OVMF tracked删除、许可证cutover、Prepare v1和typed terminal分类修复已进入当前`HEAD`。上述验证绑定当前`HEAD`对应的最近clean checkpoint；本轮未提交
  文档修改未重新执行这些验证，且任何checkpoint都不等同于ReleaseTransaction生成的release证据。
- Release必须由clean、已提交tree上的Scaffold ReleaseTransaction生成content-addressed result和receipt；旧`milestone-snapshots/`目录及
  `make milestone-snapshot`入口已经删除。
- 当前Release实现只比较起止`content_identity`，尚未在子结果接收点、结束和receipt前验证同一`commit + content identity + dirty=false`；
  修复前不能生成可信Pre-Pivot milestone receipt。
