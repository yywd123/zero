# 历史 ABI Checkpoint

本目录保存某个阶段或 commit 当时使用的精确 syscall、rights、object、descriptor 和协议契约。

- `phase3-v1.md`：Endpoint、wait、memory slice 与 private futex checkpoint。
- `phase4-v1.md`：Init、spawn 与 registry checkpoint。
- `phase5-device-v1-superseded.md`：已被取代的 Device snapshot/claim V1。

除非 `../lifecycle.md` 记录了显式 stable promotion，否则这里的编号和布局都可在迁移全部消费者后重置。
