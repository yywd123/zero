# 历史 ABI Checkpoint

本目录保存某个阶段或 commit 当时使用的精确 syscall、rights、object、descriptor 和协议契约。

- `phase3-v1.md`：Endpoint、wait、memory slice 与 private futex checkpoint。
- `phase4-v1.md`：Init、spawn 与 registry checkpoint。
- `phase5-device-v1-superseded.md`：已被取代的 Device snapshot/claim V1。

历史检查点不建立稳定承诺，但其编号也不能仅在迁移仓库内消费者后复用。实验分配的重置、永久占位和复用证明统一服从`../lifecycle.md`；
缺少完整审计时使用新编号或保留永久占位。
