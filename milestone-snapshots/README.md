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

该命令要求工作树已经提交且保持 clean，随后执行完整的软件与 QEMU aggregate Gate，确认执行期间
`HEAD` 未发生变化，再归档该 commit 对应的实际产物。快照内容由 Git 跟踪，并且不会被
`make clean` 删除。

里程碑快照是可追溯的阶段性开发检查点，不是正式硬件发布，也不能替代外部固件或真机测试证据。
以后可以将同一组文件附加到仓库 Release 或上传到 CI artifact storage，便于下载和长期保存。
