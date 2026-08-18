# 实验Registry契约

Registry当前具有四个彼此独立的实验身份，不能从其中一个的版本推导其他身份：

真实Registry actor enrollment还必须携带有效的`zero_experimental_contract_identity_t`。该身份绑定到内存中的enrollment、provider
publication和publish transaction；commit发现过期或不匹配时终止事务且不留下可发现publication。它不进入Registry Wire V1布局。

- 原生应用编程接口（API）纪元：`ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH == 1`，覆盖参与者和运行时入口。
- 服务协议纪元：`ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH == 1`，覆盖发布、连接、观察、重新扫描、会话和监督语义。
- Registry Wire V1线格式：`ZERO_EXPERIMENTAL_REGISTRY_WIRE_FORMAT_VERSION == 1`，只标识序列化字节格式。
- 子进程启动包格式：`ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_VERSION == 1`，只标识启动块布局和角色编码。

精确来源：

- 原生API身份定义：`include/service/experimental/registry_api.h`；调用入口位于`registry_runtime.h`。API纪元1还包括
  `zero_experimental_registry_backend_t`嵌入的`registry_worker_backend_t`公开布局。
- 服务协议身份定义：`include/service/experimental/registry_protocol.h`；本文及`registry.h`定义类型化协议状态和结果。
- Wire线格式：`include/zero/experimental/registry_wire.h`；魔数`0x5a524547`、协议版本1、描述符版本1。
- 子进程启动包：`include/service/experimental/registry_actor.h`；魔数`0x5a524342`、版本1和角色`1..8`。该文件中的`actor`指事件循环执行器。

服务协议纪元1的规范状态如下：

| 类别 | 已登记符号和值 | 语义范围 |
|---|---|---|
| 结果 | `REGISTRY_OK..REGISTRY_INTERNAL_ERROR = 0..10` | 成功、拒绝、缺失、冲突、资源不足、过期、死亡、溢出和内部失败 |
| 发布槽 | `REGISTRY_PUBLICATION_FREE/PREPARED/LIVE/REMOVING = 0..3` | 空闲、准备、可发现和移除中 |
| 观察事件 | `REGISTRY_EVENT_ADDED/REMOVED/OVERFLOW = 1..3` | 增加、移除和要求重新扫描 |
| 发布关系 | 准备、可发现、移除中、已移除或准备/提交失败 | 提交成功后可发现；提供者死亡进入移除并产生可查询终止结果 |
| 连接与会话 | 请求、已连接、关闭中、已关闭或确定拒绝/提供者死亡 | 成功时固定协议纪元、双方身份和签发者；禁止不透明重定向 |
| 观察关系 | 活动、要求重新扫描、重新扫描中、活动或已关闭 | 溢出后必须显式重新扫描；关闭或责任主体死亡产生终止结果 |
| 重新扫描 | 已打开、有分页结果、完成、过期或已关闭 | 游标固定Registry实例和协议纪元；过期不回退到最新实例 |
| 监督关系 | 提供者活动、提供者死亡、后继可发现 | 后继是新提供者实例；旧会话和能力不转移 |

`REGISTRY_DISPATCH_*`只描述当前实现的内部事务处置，不属于服务协议状态或兼容承诺。

Wire V1固定消息头、发布/连接/观察/重新扫描描述符、属性记录、操作码、结果、上限和快照记录步长的字节编码。它不冻结内存中的Registry
对象模型、工作事务算法、事件循环执行器调度、端点规划、服务部署或原生C符号。服务协议结果到Wire结果必须经过显式类型化映射，不能依赖数值相等
或强制类型转换。

当前事件循环执行器、工作执行器和编解码器与Wire V1共同发布，并可在内部使用其容量；这只是精确软件包依赖，不合并四个身份。引入Wire V2时可以
保留API纪元1和协议纪元1并增加适配器；只有API入口或协议可观察语义变化时才推进对应纪元。

Registry当前使用Endpoint实验纪元1和Memory Slice实验纪元1。Wire V1消息不会恢复历史Endpoint V1系统调用编号或附件语义；描述符令牌和
返回的能力句柄是在当前实验服务协议下传递的进程局部原生值，不是可移植持久权限。

Registry当前没有稳定分叉提案、兼容承诺或项目负责人批准。生产环境使用、宿主/QEMU测试通过、`V1`字节格式后缀和Phase 4历史里程碑
都不表示稳定。原生API、服务协议、Wire字节或启动包中的任一不兼容变化只推进对应身份；只有确实需要多个Wire格式共存时才建立新的格式身份。
