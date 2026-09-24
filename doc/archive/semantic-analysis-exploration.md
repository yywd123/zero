# 静态语义分析探索归档

状态：`ARCHIVED; NON-AUTHORITATIVE`

本文只记录Zero仓内静态语义分析探索的结论和迁出边界，不是当前Analyzer、Build、Scaffold、Prepare或Gate契约。完整历史设计与实现由Git追溯；当前事实以`../status/current.md`和`../status/current_todo.md`为准。

## 结论

- Zero曾探索以独立Clang进程、AST/CFG事实和跨TU分析替代部分token/正则源码检查。
- Clang C++ API和`libclang-cpp`不提供跨release稳定ABI，独立进程比Python native binding更适合作为隔离边界。
- Analyzer的规则、私有事实模型、CLI、conformance和release应由独立外部项目拥有；Zero只在真实release形成后作为普通consumer重新提案。
- 原候选中的canonical IR、Action Request/Result、BuildTransaction、`SVF-*`阶段和Zero-specific Gate均未成为当前契约，不能从本归档恢复authority。
- 仓内探索从未接入Scaffold、Prepare、BuildResult、Release aggregate、production artifact或required Gate。

## LLVM工具证据

探索固定过LLVM 20.1.8官方Linux X64 archive：

```text
size: 2021269412 bytes
SHA-256: 1ead36b3dfcb774b57be530df42bec70ab2d239fbce9889447c7a29a4ddc1ae6
archive members: 10570
ordinary expanded bytes: 11585544520
candidate tree entries: 10571
tree identity: f6ead99455558f75214c000920e37ac6d69bfc81088615c1b4b11f04f6eb86d6
```

只读bounded inventory完成并通过合成反例。Manual safe extractor实现了exact-hash snapshot、anchored/no-follow/no-overwrite staging、content复验、`syncfs`和`RENAME_NOREPLACE`发布，并覆盖mutation、binding、lock、race、signal commit、writeback和rollback反例。

固定archive真实提取分别在1800秒和3600秒host预算耗尽，均未发布tree；最终证据保持`INCOMPLETE`。该结果不能证明runtime closure、required member role或license/NOTICE admission。

## 历史提交

- `78fa860`：冻结Semantic验证实验契约。
- `4619eef`：实现Semantic实验契约哈希基础。
- `a1134d4`：实现LLVM归档只读安全审计。
- `6e7402b`：实现LLVM归档安全提取器并形成迁出前checkpoint。

## 当前边界

- Zero不保留Analyzer实现、manual LLVM provisioning或active Semantic TODO。
- 当前Repository source checker仍只证明各自声明的受限token、字符串或结构事实，不能外推为完整语义证明。
- 外部Analyzer未来向Zero提供结果时，必须独立确认artifact identity、runtime closure、输入snapshot、result语义、失败终态和Gate owner；外部项目存在本身不建立Zero集成authority。
