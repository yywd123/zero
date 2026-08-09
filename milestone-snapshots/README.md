# 里程碑快照

本目录用于保存经过验证的阶段性开发里程碑。每份快照写入
`milestone-snapshots/<git-commit>/`，包含：

- `libzero.so`
- `zero.efi`
- `manifest.txt`

历史快照由旧Make入口生成；新的里程碑验证使用：

```sh
./scaffold release milestone
```

该事务要求工作树已经提交且保持 clean，执行仓库机械检查，并以TCG运行完整QEMU aggregate Gate，
其中包括Release 1/2/4/8 CPU topology：单核只允许并要求记录remote-only项目skip，2/4/8核不允许skip。
integration Gate完成后，同一有序事务构建并内容寻址归档ProductionArtifactSet，先执行
production init证据链、test marker隔离、ELF/PE契约与包含`.production_init`的可复现性静态检查，再把
归档EFI的精确SHA-256复制到ESP并直接启动production smoke。只有同hash smoke通过后才生成
`scaffold.milestone-receipt.v1`。

`production_init.bin`只从Git跟踪的NASM source生成到当前output variant；`container.S`显式依赖并
`incbin`该路径。源码树中ignored `.bin`不是构建输入或校验oracle。receipt绑定commit/content identity、
artifact-set、实际artifact hash、TCG和本次实际完成的Gate profile。该机制防误用和串错本次Gate，不是签名，也不抵抗
拥有仓库写权限的恶意维护者。快照内容由 Git 跟踪，并且不会被`make clean`删除。

里程碑快照是可追溯的阶段性开发检查点，不是正式硬件发布，也不能替代外部固件或真机测试证据。
以后可以将同一组文件附加到仓库 Release 或上传到 CI artifact storage，便于下载和长期保存。
