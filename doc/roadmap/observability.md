# 日志、Trace、Audit 与 Panic

## Identity

状态：`CONFIRMED`

- 每个 kobject具有稳定 64-bit debug ID，仅用于诊断，不可升级或授权。
- PID/TID只用于用户发现和展示。
- capability generation、device claim generation、service generation必须在记录中明确区分。
- 普通日志默认不输出 raw kernel pointer；panic诊断如需输出必须明确标记。
- 测试machine evidence使用独立versioned record，区分backend声明配置和guest实际枚举配置；它是诊断/证据identity，
  不是capability identity或可信attestation。
- SMBIOS UUID、主板/机箱序列号、MAC地址等稳定唯一标识默认不进入公开日志。需要区分同型号实体机时使用本地machine label
  或带项目salt的hash，并保持原值不离开受控测试记录。

## Kernel Log

- 使用 per-CPU bounded ring buffer，写入路径不无界分配。
- record包含 monotonic timestamp、CPU、severity、subsystem/event ID、相关 debug IDs和有界 payload。
- buffer满时丢弃低优先级记录并累计 dropped count，不能阻塞 IRQ/NMI。
- capability值、完整用户指针、内存内容和密钥默认不输出。
- firmware、SMBIOS、ACPI和PCI文本/标识都按不可信输入处理：限长、过滤控制字符、使用有界record，并显式报告截断或解析失败。
- ring 3 observability service负责收集、格式化和持久化；其死亡不阻塞 kernel。

## Trace 与 Audit

- trace默认关闭或按 subsystem采样，不作为正确性依赖。
- debug grant/write/patch、device claim/revoke、root authority delegation等敏感 audit event由内核生成，用户服务不能伪造。
- syscall interception attach、rights grant、rewrite/emulate/deny、timeout、server death和detach属于敏感
  audit event；默认record只保存identity、action和result，不记录完整register参数或用户内存内容。
- syscall、IPC、fault、process exit和service restart通过 debug ID/generation关联。
- audit记录 grant、renew、expire、revoke、detach和失败结果。

## Panic

- panic owner使用原子 election，其他 CPU通过 NMI stop protocol停止并ack。
- panic路径不依赖普通 allocator、用户服务或可阻塞日志锁。
- 输出至少包括 CPU registers、CR2/CR3、IDT/GDT/TSS、current thread/process、kernel stack range、entry reason和scheduler ownership。
- panic完成后在 integration mode写 debug-exit panic code；普通 boot进入明确 halt/reboot policy。
- NMI/IST路径使用最小 lock-free/bounded output，不能重入普通 formatter的复杂路径。

## Exit/Fault Records

- process/thread final record使用 size/version前缀。
- primary reason由首次 DYING transition确定，secondary events作为flags/audit。
- record随 kobject strong lifetime可读；observability service可保留有界摘要，但摘要不授予authority。
