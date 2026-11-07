# ABI 文档入口

本文是精确ABI文档的导航入口；成熟度、实验换代和稳定分叉事实由`lifecycle.md`拥有。
当前各责任域使用现有单一实验纪元且没有stable fork。未来出现真实stable fork需求时，再按实际consumer和兼容义务评估revision identity。

- `lifecycle.md`：原生ABI、服务协议、线格式/持久数据格式和外部兼容配置档的全局兼容承诺索引、编号分配清单、实验主线、稳定分叉、
  破坏性换代和持久迁移规则。
- `experimental/pci-window.md`：PCI ECAM window 实验纪元1对象、OPEN/DESCRIBE 和 authority 边界。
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

当前没有任何stable fork。`lifecycle.md`记录成熟度、兼容承诺和编号审计索引；各`experimental/`专题文档、public header、contract source、
dispatcher和显式Codec分别拥有其范围内的精确事实。

Compiler/`static_assert`、Codec测试、定向行为测试和review只证明各自声明的范围，不因公开命名、Gate通过或历史checkpoint自动建立兼容义务。
未来出现真实stable identity时，再按现实consumer和分发边界记录其精确契约、deprecation及withdrawal事实。
