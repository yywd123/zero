# 术语表

本文解释 Zero 代码中常见的概念和缩写，面向只有基本裸机知识的读者。

## 执行与并发

<dl>
<dt>process（进程）</dt>
<dd>资源、address space 和 capability table 的容器。它不直接等于可执行实体。</dd>

<dt>thread（线程）</dt>
<dd>实际的调度和执行单元。当前代码中的结构是 <code>thread_t</code>（位于 <code>include/kernel/sched.h</code>）。这不是 ring 0 kernel thread，而是 ring 3 用户线程的内核记录。</dd>

<dt>task（历史名称）</dt>
<dd>早期代码曾使用 <code>task_t</code> 表示调度实体；当前已经统一为 <code>thread_t</code>。旧文档或历史讨论中的 task 通常指现在的 thread record。</dd>

<dt>address space（地址空间）</dt>
<dd>一组虚拟地址到物理地址的映射。当前代码中 <code>address_space_t</code> 直接暴露 <code>pgd_t *</code>（页表根）。设计上同一 process 的多个 thread 共享 address space。</dd>
</dl>

## 内存管理

<dl>
<dt>page frame / physical page（物理页）</dt>
<dd>4 KiB 对齐的物理内存块。每个物理页有一个对应的 <code>page_t</code> 元数据记录。</dd>

<dt>page_t</dt>
<dd>每个物理页的元数据结构体（<code>include/mm/pmem.h</code>）。使用 <code>flags</code> 字段区分当前用途（SLUB 页 / buddy block / 页表页）。同一时刻只有一种用途有效，对应的 union 字段（<code>slub_priv</code> 或 <code>buddy_priv</code>）才有意义。</dd>

<dt>buddy allocator（伙伴分配器）</dt>
<dd>以 2^order 个连续物理页为单位分配内存。order 范围 0（4 KiB）到 10（4 MiB）。按物理地址范围分为三个 zone（DMA / DMA32 / Normal）。</dd>

<dt>SLUB allocator</dt>
<dd>在 buddy 分配的物理页上切割出固定大小的对象。不同对象大小对应不同的 SLUB cache。</dd>

<dt>kmalloc</dt>
<dd>内核堆分配的通用入口。根据请求大小选择 SLUB cache，按是否指定 DMA/DMA32 flag 选择 memory zone。</dd>

<dt>memory object</dt>
<dd>用户态可操作的连续内存对象（<code>include/mm/memory_object.h</code>）。包含逻辑 size、物理页列表、权限保护位（seal）和映射信息。同一 object 可映射到多个 address space，但每个 address space 最多一次。</dd>

<dt>higher half（高半地址）</dt>
<dd>物理地址加上一个固定的偏移量（<code>g_machine_conf.vmem_higher_half_mask</code>，通常为 <code>0xffff800000000000</code>），得到内核可以直接使用的虚拟地址。这种恒等映射使得内核代码可以用虚拟地址直接访问任意物理地址。</dd>

<dt>vmem_higher_half(paddr)</dt>
<dd>将物理地址转换为 higher-half 虚拟地址的宏。</dd>
</dl>

## 页表与虚拟内存

<dl>
<dt>PGD / P4D / PUD / PMD / PTE</dt>
<dd>x86_64 多级页表的各级目录。4 级分页下依次为 PGD → PUD → PMD → PTE。PTE 最终指向实际物理页。</dd>

<dt>TLB（地址转换缓存）</dt>
<dd>CPU 内部缓存虚拟地址到物理地址的转换结果。修改页表后需要通过 <code>invlpg</code> 清除对应缓存。</dd>

<dt>TLB shootdown</dt>
<dd>当某个 CPU 修改了共享的页表，必须通知其他正在使用该页表的 CPU 清除其本地 TLB 缓存。通过 IPI（核间中断）实现。</dd>

<dt>IPI（核间中断）</dt>
<dd>一个 CPU 向其他 CPU 发送的中断，用于触发 reschedule、TLB shootdown 等操作。</dd>

<dt>canonical address（规范地址）</dt>
<dd>x86_64 规定用户态地址只能在低 48 位有效范围（<code>0x0000000000000000</code> 到 <code>0x00007FFFFFFFFFFF</code>）。超出范围的地址会产生 General Protection Fault。</dd>
</dl>

## 调度与同步

<dl>
<dt>running_cpu</dt>
<dd>当前占有该 thread 的 CPU APIC ID。<code>THREAD_CPU_NONE</code> 表示该 thread 不在任何 CPU 上。只有 <code>running_cpu == THREAD_CPU_NONE</code> 时才能加入 run queue。</dd>

<dt>deferred reaper（延迟回收器）</dt>
<dd>thread 退出时不能在自己的 kernel stack 上释放自己，需要将退出 thread 放入 reaper 队列，由后续调度入口异步回收 kernel stack、thread metadata 和关联的 process。</dd>

<dt>spinlock（自旋锁）</dt>
<dd>互斥锁，获取时自动关中断（<code>cli</code>），保存中断标志到返回的 <code>irq_flags_t</code>。释放时恢复之前的中断状态。支持嵌套。</dd>

<dt>intrusive list（侵入式链表）</dt>
<dd>链表节点（<code>list_node_t</code>）嵌入在目标结构体内部，不单独分配。用 <code>container_of</code> 从节点地址反推所属结构体地址。见 <code>include/utils/list.h</code>。</dd>

<dt>container_of</dt>
<dd>根据结构体成员的地址，计算出包含它的完整结构体地址。使用了 GCC 的 <code>typeof</code> 和语句表达式扩展。示例：已知 <code>node</code> 是某个 <code>thread_t</code> 的 <code>run_queue_node</code> 成员，反推出该 <code>thread_t</code> 的指针。</dd>

<dt>操作准入票据（operation admission ticket）</dt>
<dd>长操作在对象仍接受新操作时取得的内部执行权。对象进入关闭或撤销状态后禁止发放新票据，但已经取得票据的操作可以按专题契约完成或回滚。票据通常同时阻止资源cleanup越过仍在执行的操作。</dd>

<dt>准入截止点（admission cutoff point）</dt>
<dd>对象从接受新操作切换到拒绝新操作的原子状态转换。它只确定哪些操作还能取得准入票据，不一定是该对象全部并发效果的单一全局线性化点。</dd>

<dt>不可逆提交点（irreversible commit point）</dt>
<dd>事务从可完整回滚切换为只能按正常生命周期继续处理的时刻。到达该点后，系统调用不得再把已提交效果改成普通错误返回；之后发生的close或revoke属于新的并发事件。</dd>

<dt>幂等结果发布点（idempotency result publication point）</dt>
<dd>构造型操作把稳定结果发布给相同请求重试者的时刻。发布前重试可以得到<code>-EINPROGRESS</code>，发布后应得到同一已提交结果或该结果随后被撤销的终态。</dd>

<dt>Capability托管对象（capability escrow object）</dt>
<dd>由capability层拥有、对transport隐藏内部布局的有界authority暂存对象。它在send与receive之间持有lineage node、authority reference和MOVE accounting provenance，transport只持有不透明强引用。</dd>

<dt>预留固定引用（reservation pin）</dt>
<dd>只要capability table中仍有属于某次事务的不可见预留slot，就额外保持事务对象存活的强引用。它防止table destroy或并发abort通过<code>reserved_owner</code>访问已经释放的对象。</dd>

<dt>接收cookie（receive cookie）</dt>
<dd>标识某次具体接收预留的非零generation token。旧预留被abort或table destroy终结后，即使同一托管对象建立了新预留，旧cookie也不能操作新slot。</dd>
</dl>

## 中断与异常

<dl>
<dt>interrupt frame（中断栈帧）</dt>
<dd>中断或异常发生时，CPU 在栈上自动压入的一组寄存器（SS、RSP、RFLAGS、CS、RIP 等）。加上后续手工保存的通用寄存器和 FXSAVE 区域，构成完整的 <code>intr_regs_frame</code>。</dd>

<dt>IDT（中断描述符表）</dt>
<dd>x86_64 的中断向量表，每个条目指向对应的中断处理函数入口。通过 <code>lidt</code> 加载。</dd>

<dt>syscall（系统调用）</dt>
<dd>用户态请求内核服务的标准入口。当前使用 <code>int 0x80</code>（未来可能切换为 <code>SYSCALL/SYSRET</code>）。</dd>

<dt>kernel entry stack（内核入口栈）</dt>
<dd>每个 thread 有独立的 32 KiB 内核栈，用于从 CPL3 进入 syscall、异常或中断时的 ring 0 执行。两侧各有一页 non-present guard page。</dd>

<dt>#PF（page fault / 缺页异常）</dt>
<dd>CPU 访问的虚拟地址没有有效映射时产生。CPL3 page fault 只终止当前 process；CPL0 page fault 触发 kernel panic。</dd>
</dl>

## 启动

<dl>
<dt>UEFI（统一可扩展固件接口）</dt>
<dd>现代 x86 平台的固件接口标准，取代传统 BIOS。提供内存映射、启动服务、运行时服务等。</dd>

<dt>EFI entry（EFI 入口）</dt>
<dd>内核从 UEFI 固件接收控制权的入口函数（<code>kernel_entry</code>）。在此完成 ELF 重定位、提取加载选项、构建新页表、跳转到 higher half。</dd>

<dt>LA57</dt>
<dd>x86_64 的 5 级页表扩展。当前 Zero 暂时只支持 4 级分页（48-bit 虚拟地址）。如果固件以 LA57 启动，会立即 panic。</dd>
</dl>

## 能力与对象模型

<dl>
<dt>capability（能力）</dt>
<dd>进程对内核对象（kobject）的引用条目，由 rights、generation 和 slot 状态组成（<code>capability_entry_t</code>，<code>include/kernel/capability.h:74</code>）。用户侧只持有 handle；对象类型、rights 和 flags 永远从内核 table entry 读取，不能相信用户提供的位。</dd>

<dt>handle（句柄）</dt>
<dd>用户侧对 capability 的引用，由 slot 和 generation 组成。<code>CAP_HANDLE_INVALID=0</code>。slot 是 32-bit ABI，当前表只开放 <code>CAP_TABLE_MAX_SLOTS</code> 个；generation 防止旧 handle 复用命中新对象。</dd>

<dt>rights（权限位）</dt>
<dd>capability 条目里的 <code>uint64_t</code> 权限掩码。按对象类型解释的 symbolic rights，例如 <code>ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT</code>。</dd>

<dt>kobject（内核对象）</dt>
<dd>capability 可引用对象的公共生命周期头（<code>include/kernel/kobject.h:56</code>）。包含 type、<code>strong_refs</code>、lifecycle、release 回调和 retire 队列指针。<code>strong_refs</code> 只保证对象内存仍存在，具体操作还要检查 lifecycle。</dd>

<dt>last-put（最后一个引用释放）</dt>
<dd><code>strong_refs</code> 从 1 归零的时刻。release 不能在调用栈内直接执行，必须把对象挂入 retire 队列，在无 ranked lock 的 reaper 安全点统一析构。<code>kobject.c:96</code> 对"在 ranked lock 上下文里 last-put"直接 panic。这是全项目最重要的一条引用计数不变量。</dd>

<dt>retire queue（退役队列）</dt>
<dd>last-put 后对象挂入的延迟析构队列。kobject、process、wait 各有 typed 队列，由 reaper 按 budget 有界回收（<code>kobject_reap</code>）。进入队列前检查 <code>retire_queued</code> 防重复退役。</dd>

<dt>reaper（回收器）</dt>
<dd>在 scheduler/idle 安全点执行物理析构的机制。与"deferred reaper"词条互补：这里强调它必须运行在无 ranked lock 上下文，且按预算分批执行，不能在中断/锁路径内做完整析构。</dd>

<dt>lifecycle（对象生命周期）</dt>
<dd>kobject 的 <code>KOBJECT_LIVE</code> / <code>KOBJECT_CLOSING</code> / <code>KOBJECT_DEAD</code> 状态。<code>kobject_try_get_live()</code> 只允许在 LIVE 阶段开始的 operation 取得引用；<code>kobject_begin_close()</code> 原子发布 LIVE→CLOSING，之后新操作返回 <code>-EOBJCLOSED</code>，已有引用仍可安全完成。</dd>

<dt>ownership（所有权，注意三义）</dt>
<dd>(1) CPU ownership：<code>running_cpu</code> 占有该 thread 的内核栈，见 <code>include/kernel/sched.h:7</code> 的不变量注释；(2) capability ownership：<code>capability_detach</code> 携带的 operation reference 和已脱离的 derivation 在 <code>capability_detach_release()</code> 之前一直有效；(3) 引用交接：last-put 把对象所有权交给 process/typed reaper。看到"ownership"时先确认是哪一层。</dd>

<dt>epoch（世代，注意多义）</dt>
<dd>指"不兼容变更的世代"。主要用法：(1) ABI epoch——experimental 接口不兼容修改必须推进，消费者必须一起迁移，见 <code>doc/abi/lifecycle.md:62</code>；(2) Device scan/resource epoch——<code>include/zero/experimental/device.h</code> 里描述符的 epoch 字段；(3) Registry/stream epoch。epoch 与 generation 的区别：epoch 是跨代不兼容的标记，generation 是同代内防复用的计数。</dd>

<dt>generation（代，注意四义）</dt>
<dd>(1) capability slot generation——防 ABA 和 handle 复用，slot RETIRED 后进程生命周期内永久停用；(2) registry/endpoint publication generation；(3) wait-token generation；(4) TLB 页表 generation。必须按上下文区分，不能混用。</dd>

<dt>capability escrow（能力托管）</dt>
<dd>capability 层拥有、对 transport 隐藏内部布局的有界 authority 暂存对象（<code>cap_escrow_t</code>）。见本表"Capability托管对象"词条；transport（如 endpoint）只持有不透明强引用，发布/接收细节由 capability 层管理。</dd>

<dt>Native Image（原生镜像）</dt>
<dd>Experimental Device ABI epoch 1 的初始化镜像接口（<code>include/zero/experimental/native_image.h</code>）。production child 以 flat 镜像形式 bootstrap，Wire V1 定义字节格式，见 <code>doc/abi/experimental/native-image.md</code>。</dd>
</dl>

## 设备、发布与服务

<dl>
<dt>personality（人格 / 构建变体）</dt>
<dd>同一内核源码的构建变体，决定 artifact 目录、静态 Gate 和 smoke 预期（<code>scaffold.toml</code> 的 <code>personality = "production"/"integration"</code>）。production 下再分 generic 与 device-acceptance 两种 init profile，各自有独立 artifact 与归档 identity；两者都运行在QEMU q35 machine上。</dd>

<dt>device claim（设备声明事务）</dt>
<dd>把设备资源（PIO/MMIO/IRQ）授权给目标进程的状态机事务（<code>include/kernel/device_claim.h</code>）：BUILDING → PREPARED → COMMITTING → COMMITTED（或 ABORTED）→ REVOKING → TERMINAL_RELEASED / TERMINAL_QUARANTINED / TERMINAL_REMOVED。提案有 TTL，提交通过 capability publication 安装进目标进程。</dd>

<dt>device profile（声明画像）</dt>
<dd>claim 事务要求的资源快照：required/optional resource、类型（PIO=1/MMIO=2/IRQ=3）、cache type、expiry 和 risk kind。第一 epoch 只支持 REQUIRED。</dd>

<dt>publication（发布）</dt>
<dd>claim 结果通过 <code>capability_publication_reservation_set_t</code> 把新 capability 安装进目标进程的表；用预留 slot + 原子切换避免中途可见半安装状态。</dd>

<dt>lease（租约）</dt>
<dd>userspace 概念（无内核头文件定义）：Registry/endpoint 在 publish 时向 endpoint 请求的临时 authority（如 <code>user/service/registry_backend.c</code> 的 <code>endpoint_plan_request</code>）。租约在计划/发布期间有效，失败即释放。</dd>

<dt>Registry（注册表服务）</dt>
<dd>experimental epoch 1 服务接口（<code>doc/abi/experimental/registry.md</code>），提供 backend/actor 的 publish、resolve、plan 和 lease 语义，Wire V1 字节格式。backend 与 actor 是分离的 host 单元。</dd>

<dt>spawn（派生）</dt>
<dd>构造进程/线程的 userspace 服务层（<code>user/service/core/spawn.c</code>），校验 cap_install 的 object type 与 source，禁止普通进程安装越界类型。</dd>
</dl>

## 验证与构建（Scaffold）

<dl>
<dt>BuildSpec / RunSpec / ReleaseSpec / ImageSpec</dt>
<dd><code>scaffold.toml</code> 里的 profile 模型：BuildSpec 描述构建的 make 输入与产物；RunSpec 描述 QEMU 测试的 seed/iterations/inject/profile；ReleaseSpec 描述有序 Release 步骤（Check/Build/Debug/production-artifacts/production-smoke）；ImageSpec 描述测试 boot media。TOML 是唯一人工配置源，JSON 只是派生结果。</dd>

<dt>build identity / content identity</dt>
<dd>BuildResult 的不可变标识：包含 Git commit、tracked diff、untracked 内容、compiler、mode、配置和 artifact hash。Debug 的 <code>ensure/reuse/never</code> 策略据此拒绝 stale 或内容不匹配的复用。</dd>

<dt>ProductionArtifactSet（归档集）</dt>
<dd>内容寻址归档目录（<code>output/scaffold-releases/&lt;identity&gt;/</code>），软件artifact包含 libzero.so、zero.efi 和 production init；QEMU所需OVMF仅作为外部<code>execution_inputs</code>绑定，不是Zero release member。generic 与 device-acceptance 各自独立，receipt 同时绑定两者。</dd>

<dt>runner receipt（运行回执）</dt>
<dd>guest 运行结束后 shell runner 发布的 key=value 契约（<code>runner-receipt.txt</code> + <code>runner-terminal.txt</code>），绑定 run_spec/artifact_set identity、ovmf/efi/esp hash、qemu 版本和 terminal 状态。基础值语法默认保留字符串字面量；空值、空数组和空字符串分别显式写成<code>(null)</code>、<code>[]</code>和<code>""</code>，禁止<code>key=</code>。strict parser 对 missing/duplicate/unknown/malformed 一律 fail closed，schema层再解释十进制、十六进制、枚举和数组元素。</dd>

<dt>integration oracle（集成判定器）</dt>
<dd>Python 侧对 serial 输出做协议判定：boot dump 完整性、completion 行、fatal-stop 触发与 ACK、expected test count 与 skip 集合。判断结果不靠 shell grep 猜测。</dd>

<dt>boot dump（boot_dump.v1）</dt>
<dd>guest 启动期打印的结构化环境证据（CPU/内存/ACPI/IOMMU/PCI），runner 与 oracle 用它核对"被测环境确实是请求的配置"。</dd>

<dt>marker（精确标记）</dt>
<dd>serial 里需要精确计数的字符串（如 <code>zero: production init ready</code>）。production smoke 对每个 marker 要求精确次数，COM2/VGA claim 有独立 marker 集。</dd>

<dt>named injection selection（命名注入选择）</dt>
<dd>Runtime manifest中的结构化名称数组，例如 <code>inject=[boundary,sched-prepare,sched-commit]</code>。每个名称具有唯一typed ID和consumer；scheduler pause、phase4 coverage hit与fatal fault属于不同domain，数字布局不构成manifest ABI。</dd>

<dt>exact-hash smoke</dt>
<dd>production smoke 必须对"将被归档的 EFI"的精确 SHA-256 运行，不能拿默认构建路径的产物替代；归档 identity、step result 和 runner receipt 三者 hash 一致才 PASS。</dd>

<dt>TCG / KVM</dt>
<dd>QEMU 的两种加速方式。正式 release 固定 <code>ZERO_QEMU_ACCEL=tcg</code>；KVM 只用于非正式本机压力，ambient 环境不能改变归档 Gate 的执行语义。</dd>
</dl>

## 其他

<dl>
<dt>#include_next</dt>
<dd>GCC 预处理器的扩展指令，表示跳过当前目录中同名头文件，从下一个搜索路径查找。Zero 用它实现"通用头文件 + 架构补充"的分层。通用头完成定义后通过 <code>#include_next</code> 引入架构头中额外的类型和底层操作。</dd>

<dt>per_cpu</dt>
<dd>指向当前 CPU 专属数据区域的指针，通过 GS 段基址访问。在 x86_64 上实现为 <code>swapgs</code> 后的 GS 段偏移访问。</dd>

<dt>MMIO（内存映射输入输出）</dt>
<dd>把设备寄存器或设备显存映射到处理器地址空间后，通过普通load/store指令访问的I/O方式。MMIO页面不是普通RAM，需要独立的authority、cache type、执行权限和撤销规则。</dd>
</dl>

## 实现命名速查（反向对照）

正向词条按"概念 → 英文 → 代码"排列；本节反向按"实现命名 → 概念 + 文档"排列，
用于从代码符号或 panic 文案反查它在讲什么。命名规范见
`doc/engineering/README.md` 的"命名与术语"。

| 实现命名 | 概念 | 文档 / 头文件 |
|---|---|---|
| `kobject_put` / `kobject_try_get` | 引用计数、last-put | `include/kernel/kobject.h`；`src/kernel/object/kobject.c:90` |
| `kobject_try_get_live` / `kobject_begin_close` | lifecycle 线性化（LIVE/CLOSING/DEAD） | `include/kernel/kobject.h:74-79` |
| `kobject_reap` / `retire_next` / `retire_queued` | retire 队列、reaper 安全点 | `include/kernel/kobject.h:61-63`；`src/kernel/object/kobject.c:103` |
| `strong_refs` | 强引用计数（只保内存存活） | `include/kernel/kobject.h:58` |
| `capability_entry_t` / `capability_table_t` | capability 条目 / 进程能力表 | `include/kernel/capability.h:74,92` |
| `cap_handle_t` | handle（slot+generation） | `include/kernel/capability.h:53` |
| `cap_escrow_t` / `cap_escrow_receive_cookie_t` | 能力托管对象、接收 cookie | `include/kernel/capability.h:57,115` |
| `cap_slot_state_t`（FREE/OCCUPIED/RESERVED/RETIRED） | slot 状态机、防复用 | `include/kernel/capability.h:66-72` |
| `running_cpu` / `THREAD_CPU_NONE` | CPU ownership 不变量 | `include/kernel/sched.h:7-13,33` |
| `thread_t` | 用户线程的内核记录 | `include/kernel/sched.h`；`doc/learning/scheduler.md` |
| `wait_operation` / `wait_operation_create` | 等待操作（wait token 关联） | `include/kernel/wait_operation.h` |
| `device_claim_transaction_t` | 设备声明事务状态机 | `include/kernel/device_claim.h:28` |
| `zero_experimental_native_image_t` | Native Image（epoch 1） | `include/zero/experimental/native_image.h`；`doc/abi/experimental/native-image.md` |
| `personality`（production/integration） | 构建变体 | `scaffold.toml`；`tools/scaffold/config.py` |
