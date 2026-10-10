# Owner-Death Lifetime Anchor当前实现契约

通用`lifetime_anchor`/`lifetime_subscription`由Endpoint和Experimental Device claim共同使用：

- Process只发布anchor death，不认识每一种被绑定对象类型。
- Concrete object通过subscription定义shutdown/detach policy。
- Capability transfer与lifetime binding正交，转移handle不自动改变owner。
- Process teardown不得重新增长`owned_endpoints/owned_notifications/owned_*`式类型列表。
- Death callback可返回cleanup debt；process finalization等待subscription显式完成并drain。

Process construction token 的局部引用转交：成功 exit claim 在 `state_lock` 下把
`process_construction_commit_locked()`交出的现有引用放入
`exit_completion_construction_token`，不额外 try-get。subscription commit 的 put
只从两引用减为一；可能 last-put 的剩余引用由已有 exit completion 在所有 ranked
lock 外先取出并清槽，再 put，随后执行 death publication/wake。对应 completion 的
process 强引用和 `exit_completion_pending` 阻止 process 提前析构或 finalization。
重复/失败 claim 在状态拒绝分支返回，不读写他人的槽；owner publication 已赢时
commit 返回 false，不接管 token，仍由 owner-death callback 清除 construction 槽并释放。
这不新建 cleanup 框架、不改变 DYING/primary 或 root main 的 scheduler 仲裁。

当前偏差和后续工作见`../status/current.md`与`../status/current_todo.md`；长期lifecycle约束见`../roadmap/capability.md`。
