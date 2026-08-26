# ABI 文档入口

KARCH-011同步修订状态：`CONFIRMED; EFFECTIVE`

KARCH-013候选状态：`PROPOSED; NOT EFFECTIVE`。拟以每责任域`(base_revision, unstable_epoch)`替代单epoch；确认和逐域迁移前，下列纪元1
文档继续描述当前实现，不能自动映射。见`doc/architecture/abi-revision-identity.md`。

生效边界：KARCH-011已最终确认；既有导航和非KARCH-011规则继续有效，`KARCH-011同步规则`及显式稳定分叉改写已原子采用。精确原子采用/取代
集合见`doc/architecture/kernel-architecture.md`第11节“十五份同步采用与取代矩阵”。

- `lifecycle.md`：原生ABI、服务协议、线格式/持久数据格式和外部兼容配置档的全局兼容承诺索引、编号分配清单、实验主线、稳定分叉、
  破坏性换代和持久迁移规则。
- `experimental/device.md`：实验Device纪元1对象、事务、记录和撤销契约。
- `experimental/device-schema.md`：Device编号登记、配置、记录、操作、错误、上限和内部发布事务的字段级契约。
- `experimental/construction.md`：Construction实验纪元1系统调用、描述符、权限、状态和线性化契约。
- `experimental/wait.md`：Wait实验纪元1令牌、进程私有futex、进程等待和终止语义。
- `experimental/waitset-design.md`：Waitset实验纪元1系统调用、来源就绪、修改和生命周期契约。
- `experimental/ipc.md`：Memory Slice与Endpoint实验纪元1描述符、事务、错误、死亡和上限契约。
- `experimental/call-design.md`：Call/Completion实验纪元1接纳、回复权限、期限和终止结果契约。
- `experimental/native-image.md`：Native Image实验纪元1与Wire V1字节格式边界。
- `experimental/spawn.md`：Spawn实验API纪元1、事务状态、提交和清理契约。
- `experimental/registry.md`：Registry原生API纪元1、服务协议纪元1与Registry Wire V1线格式的独立边界。
- `registry-compiler.md`：ABI Registry与生成工具讨论记录；完整ABI DSL当前被判定为过度设计，不生效。
- `checkpoints/`：历史阶段的精确ABI契约，用于理解旧提交和迁移测试，不自动建立兼容义务。

新的精确ABI在设计复审期间应有独立主题文档，不能只依赖公开头文件反推语义。

## KARCH-011同步规则

状态：`CONFIRMED; EFFECTIVE`

- `lifecycle.md`维护全局兼容承诺索引、显式`NONE`记录和编号分配清单；ABI、协议、数据格式和兼容配置档责任主体保存精确记录，每个稳定
  基线及其支持状态从本入口链接版本化契约。
- 建立稳定分叉时，为指定实验修订创建独立稳定身份和带不可变目录版本标签的基线目录，并从本入口记录其兼容范围；新增可观察语义创建
  新身份，不在同一身份下递增版本。原实验文档继续演进。
- 当前所有公开头文件、系统调用、线格式生产方接口和历史“稳定”名称都属于实验主线。历史检查点不要求生产环境提供兼容实现。
- 编号分配清单为每个实验区域绑定类型化身份、接口纪元、精确契约来源、换代历史和旧编号处置；发布/构建清单计算内容摘要，并由
  KARCH-007验证器请求内核签发的启动授权绑定。稳定基线目录最低保存契约、公开声明、符合性测试和发布清单，不强制实现副本。
- 破坏性换代在旧关系排空，并把调用方授权血缘派生的独立查询凭据、结果和有界防重放摘要转交故障域外纪元中立责任主体后，才删除
  旧执行面；存储责任主体不自动取得结果披露权限，也不永久保存逐操作墓碑。
