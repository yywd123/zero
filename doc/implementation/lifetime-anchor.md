# Owner-Death Lifetime Anchor当前实现契约

通用`lifetime_anchor`/`lifetime_subscription`由Endpoint和Experimental Device claim共同使用：

- Process只发布anchor death，不认识每一种被绑定对象类型。
- Concrete object通过subscription定义shutdown/detach policy。
- Capability transfer与lifetime binding正交，转移handle不自动改变owner。
- Process teardown不得重新增长`owned_endpoints/owned_notifications/owned_*`式类型列表。
- Death callback可返回cleanup debt；process finalization等待subscription显式完成并drain。

当前偏差和后续工作见`../status/current.md`与`../status/current_todo.md`；长期lifecycle约束见`../roadmap/capability.md`。
