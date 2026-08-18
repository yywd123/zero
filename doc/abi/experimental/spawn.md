# Spawn实验API契约

状态：实验API纪元1；尚未建立稳定分叉。

`include/service/experimental/spawn.h`是当前公开声明，`ZERO_EXPERIMENTAL_SPAWN_API_EPOCH == 1`是唯一API身份owner（规范所有者）。
Spawn消费精确Native Image API和线格式身份，但不拥有或合并它们；对象类型别名只引用`ZERO_ABI_OBJECT_*`的原生对象分配。

`supervisor.h`、`supervisor_runtime.h`、`supervisor_backend.h`和`device_claim_spawn.h`是同一精确运行时/服务软件包内部的C组合辅助面，绑定
KARCH-007启动授权中的软件包内容摘要，不是独立进程协议、线格式或可单独升级API。其状态和值不能独立分发、协商或建立稳定分叉；一旦
出现独立生产方/消费方或跨软件包升级需求，必须先分配新的类型化接口身份并加入全局索引。

## 注册值

- 公开状态：`SPAWN_OK..SPAWN_IN_PROGRESS == 0..8`。
- 操作完成状态：`SPAWN_OPERATION_COMPLETE/PENDING == 0/1`。
- 失败阶段：`SPAWN_STAGE_NONE..POST_START == 0..7`。
- 资源类型：`SPAWN_RESOURCE_PROCESS..CAP_BRANCH == 1..6`。
- 能力操作：`SPAWN_CAP_DERIVE/MOVE == 1/2`；能力来源为`0..2`。
- 对象类型别名引用原生对象`1..7`，不形成第二组数值owner。
- 内部事务状态：`SPAWN_TRANSACTION_UNINITIALIZED..FAILED == 0..20`。

## 事务边界

`THREAD_START`是进程开始执行的唯一提交点。提交前失败必须中止准备回调、回滚能力分支、终止并等待子进程，再关闭本地资源；清理失败形成
有界、可重试的清理债务，不能把未提交子进程报告为成功。提交后失败不得回滚已经开始的执行，只能报告`SPAWN_POST_START_ERROR`并由显式
监督策略终止或接管。

接口纪元换代必须关闭旧准入，并按原绑定语义结算或隔离全部在途事务；不能透明重绑到新纪元。当前包内组合面通过
`zero_experimental_contract_identity_t`携带Spawn API epoch、Registry API/protocol epochs、非零issuer、32字节软件包摘要、
目标process identity和supervisor incarnation。Spawn完成必须验证不可变字段、目标identity和incarnation；失配或迟到结果进入
orphan reconcile并fail closed。该身份只扩展内存中的包内C辅助面，不改变Registry/Spawn public wire layout。
