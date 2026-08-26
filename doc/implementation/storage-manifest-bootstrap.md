# Storage Manifest Bootstrap当前实现契约

当前integration manifest纵切使用有界KV parser、EFI固定路径读取、boot resource handoff、seed/iterations/named injection selection/profile
导入、固定userspace payload identity/size/SHA-256、外置payload handoff及Ring 3 supervisor spawn。Payload仍是boot-lifetime opaque resource，
没有通用provider release协议。

EFI provider把有界读取的页独占copy登记为明确boot resource；语义验证由integration parser完成。Resource当前保留到boot lifetime结束。
长期storage、验证职责和release目标见`../roadmap/storage-manifest-bootstrap.md`与`../roadmap/storage-runtime-mainline.md`，当前偏差见
`../status/current.md`。
