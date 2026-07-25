# 里程碑快照

本目录用于保存经过验证的阶段性开发里程碑。每份快照写入
`milestone-snapshots/<git-commit>/`，包含：

- `libzero.so`
- `zero.efi`
- `manifest.txt`

使用以下命令生成快照：

```sh
make milestone-snapshot
```

该命令要求工作树已经提交且保持 clean，执行仓库机械检查，并以TCG运行完整QEMU aggregate Gate。
QEMU运行使用带测试代码的integration variant；随后同一有序recipe重建production variant，执行
test marker隔离、ELF/PE契约与可复现性静态检查，确认`HEAD`未变化后归档production产物。快照不声称
QEMU直接启动过归档二进制。aggregate完成后生成的一次性临时receipt绑定commit/tree、nonce、实际
artifact路径/hash、TCG和已完成Gate profile；archive必须校验、消费并删除它，不能仅凭HEAD字符串
直接调用。该机制防误用和串错本次Gate，不是签名，也不抵抗拥有仓库写权限的恶意维护者。快照内容
由 Git 跟踪，并且不会被`make clean`删除。

里程碑快照是可追溯的阶段性开发检查点，不是正式硬件发布，也不能替代外部固件或真机测试证据。
以后可以将同一组文件附加到仓库 Release 或上传到 CI artifact storage，便于下载和长期保存。
