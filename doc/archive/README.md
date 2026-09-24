# 历史文档

本目录只用于追溯，不是当前事实源：

- `legacy/`：已被 roadmap 专题取代的旧总体计划。
- `reviews/`：带时间或迁移背景的历史 review、审计和学习者走查。
- `gates/`：历史阶段的验证记录。
- `boot-environment-migration.md`：Boot Environment重构阶段表、接口草图和实现快照；当前契约见`../roadmap/boot-environment.md`。
- `testing-roadmap-migration.md`：测试runner、profile与证据框架迁移稿；当前长期契约见`../roadmap/testing.md`。
- `storage-runtime-mainline-planning.md`：Storage各阶段的精确ID/wire/算法历史规划；当前阶段契约见`../roadmap/storage-runtime-mainline.md`。
- `semantic-analysis-exploration.md`：仓内Clang/Semantic工具探索、LLVM证据及迁出边界；Zero当前不拥有Analyzer实现或Gate。

引用历史文档时必须同时指出当前事实源。历史文件中的阶段编号、未决问题、ABI 编码和测试数字
不能覆盖 `../status/current.md`、`../roadmap/`、`../abi/lifecycle.md` 或 `../implementation/`。
