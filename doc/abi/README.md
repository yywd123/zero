# ABI 文档入口

- `lifecycle.md`：原生 ABI 的 experimental/stable 成熟度、破坏性 reset、epoch、promotion 和持久化规则。
- `experimental/device.md`：Experimental Device epoch 1对象、事务、record和revoke契约。
- `experimental/device-schema.md`：Device numeric registry、profile、record、operation、error、limit和内部
  publication transaction的字段级契约。
- `experimental/construction.md`：Construction epoch 1 syscall、descriptor、rights、state和线性化契约。
- `experimental/wait.md`：Wait epoch 1 token、private futex、process wait和terminal semantics。
- `experimental/waitset-design.md`：Waitset epoch 1 syscall、source readiness、mutation和lifetime契约。
- `experimental/ipc.md`：Memory Slice与Endpoint epoch 1 descriptor、transaction、error、death和limit契约。
- `experimental/call-design.md`：Call/Completion epoch 1 acceptance、reply authority、deadline和terminal契约。
- `experimental/native-image.md`：Native Image experimental epoch 1与Wire V1 byte-format边界。
- `experimental/registry.md`：Registry experimental epoch 1与Registry Wire V1 byte-format边界。
- `checkpoints/`：历史阶段的精确 ABI 契约，用于理解旧 commit 和迁移测试，不自动建立兼容义务。

新的精确 ABI 在设计 review 期间应有独立主题文档；完成 promotion 后，其稳定契约仍需在此记录
兼容范围，不能只依赖公共 header 反推语义。
