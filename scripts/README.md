# 外部脚本边界

`scripts/`只容纳由Scaffold或Make直接调用的窄外部检查器。检查器必须验证需要子进程边界的构建产物或工具链属性。

- 文件必须命名为`check-*.py`或`check-*.sh`，并由`tools/scaffold/`或已追踪的Make片段直接引用。
- 构建、发布、采集、转储解码、编排、矩阵展开和开发便利入口都属于`tools/scaffold/`，只通过`./scaffold`公开。
- 临时排查命令放在仓库外；新增持久检查器必须有明确不变量、对应的Scaffold validation和repository check更新。

当前七个检查器覆盖：active-device产物、EFI可复现性、kernel-service隔离、LTO、production-init payload、release
产物和Ring 3 smoke supervisor。
