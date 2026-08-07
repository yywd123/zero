# 工程规范入口

本目录集中跨子系统通用的开发规范。子系统自己的状态机、锁和实现不变量放在
`../implementation/`，长期架构决策放在 `../roadmap/`。

## 通用规范

- `review-standard.md`：代码结构、接口归属、命名、返回值、字符串、ownership、生命周期、锁、
  原子发布、内存、硬件、文档和验证的统一审查标准。
- `phase-workflow.md`：从前置 Gate、架构讨论、ABI 文档、公共 header、实现到 milestone 的推进顺序。
- `document-centered-development.md`：文档作为可审查契约、实现与文档双向同步，以及从文档追踪到代码和验证证据的方法。
- `build-test-framework.md`：Scaffold构建事务、QEMU调试事务、失败现场保存和可选handler演进边界。
- `integration-test-authoring.md`：integration 测试的模块文件、suite/profile、backend、fixture、故障注入和
  资源闭合模板。
- `device-subsystem-boundaries.md`：Active Experimental Device 的通用机制、具体profile、publication、
  bootstrap、test backend和目录归属边界。

修改Device或integration source layout时应运行`make check-repository-static`。其中
`check-device-boundaries`和`check-integration-layout`分别约束具体设备策略不得泄漏到generic core，以及
architecture integration代码不得重新进入生产kernel目录。

新增代码规范时，优先加入 `review-standard.md` 的对应章节，不另建宽泛的 `style.md`、`rules.md` 或
`best-practices.md`。只有内容拥有独立适用范围、责任人和验证方法时才拆分新文件。
