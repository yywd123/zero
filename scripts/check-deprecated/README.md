# check-deprecated（待确认档案）

本目录存放已从活跃检查链路退役、等待人工确认的源码检查脚本副本。

## 背景

这些检查的**逻辑已完整迁入 `tools/scaffold/checkers.py`**（注册式 checker，由
`./scaffold check repository` 驱动，26 项全部通过）。`scripts/` 下原脚本是迁移前
的独立可执行副本，与 checkers.py 属于同一逻辑的两份实现。

为了避免直接删除造成不可追溯，现将重复副本集中到本目录，由维护者确认后统一
清理。**不要在本目录运行或引用这些脚本**；活跃入口只有 `./scaffold check repository`。

## 待确认清单（21 项）

```text
check-abi-namespace.py
check-active-device-integration-source.py
check-active-wait-operation-source.py
check-ap-fatal-entry-source.py
check-boot-env-boundary.py
check-capability-escrow-source.py
check-compile-commands.py
check-device-boundaries.py
check-early-direct-map-source.py
check-efi-relocator-source.py
check-integration-catalog.py
check-integration-hook-boundary.py
check-integration-layout.py
check-integration-vector-budget.py
check-interrupt-lifecycle-source.py
check-production-includes.py
check-production-profile-source.py
check-public-headers.py
check-repository-layout.py
check-test-manifest-source.py
check-vtd-capability-source.py
```

## 保留在 `scripts/` 的脚本（非本目录）

以下脚本仍被实际使用，**不属于待确认项**，继续保留在 `scripts/`：

- `check-active-device-integration-artifacts.py` — artifact 校验（`artifact_validation.py` 调用）
- `check-efi-reproducible.sh` / `check-lto.sh` — 构建时校验
- `check-kernel-service-isolation.py` — artifact 校验
- `check-production-init.py` — 构建时校验（Makefile 调用）
- `check-release-artifacts.py` / `check-ring3-smoke-supervisor.py` — artifact 校验
- `boot-dump.sh` / `check-clean-tree.sh` / `resolve-make-command.sh` / `run-concurrency-matrix.sh` — 其他工具

## 确认后清理方式

确认副本确为死代码后，执行：

```sh
git rm -r scripts/check-deprecated
```

仓库 checkers 已显式豁免本目录（`_abi_namespace` 的 exempt 与
`_repository_layout` 的 deprecated 跳过），删除前后 `./scaffold check repository`
均保持 26/26 通过。
