# PXE 替身 provider

在 QEMU 里验证「链式启动内核 + LoadFile2 取 root bundle」这条链路，不需要真 iPXE。

    tools/dev/pxe_provider/run.sh                  # 默认 production-vtd-deny-all
    PXE_PROVIDER_DEBUG=1 tools/dev/pxe_provider/run.sh   # 打开串口探针

期望输出最后两行是：

    kind=termination
    reason=root-main-thread-exit

## 为什么需要它

库存 iPXE ROM（ipxe-qemu 包里的 `efi-e1000.rom`）只把 DHCP 指定的那一个文件加载起来，
不会给被启动镜像传 initrd。真实 PXE 里传 initrd 的是 GRUB / iPXE，它们把 initrd 暴露成
`EFI_LOAD_FILE2_PROTOCOL`（Linux initrd vendor 设备路径）。本程序扮演的正是这个角色：

1. 从自己所在卷读 `\ROOT.BND` 和 `\ZERO.EFI`（走 SFS，provider 自己可以读盘）
2. 装一个带 `EFI_DEVICE_PATH_PROTOCOL`（vendor 节点 = `LINUX_EFI_INITRD_MEDIA_GUID`）的句柄，
   在上面装 `EFI_LOAD_FILE2_PROTOCOL`
3. `LoadImage` + `StartImage` 启动 `ZERO.EFI`

于是内核走的是 boot_env 里 File2 优先那条路径，不是 SFS 兜底。

## 四个坑

1. **objcopy 不生成可用的 PE `.reloc`。** ELF→efi-app 转换后，静态初始化器里的函数地址仍是
   段内偏移（实测 `file2.load_file` = `0x1300`）。在开始 `StartImage` 前固件已经把控制权给了
   子镜像，此时调进去就是跳到低地址、报 `#UD @ RIP=0xB0001`。所以协议结构体的函数指针必须在
   **运行期**赋值：`file2.load_file = serve_bundle;`。
2. **装 LoadFile2 的句柄必须同时带 device path**，否则调用方 `locate_device_path()` 找不到。
3. **bundle 必须是 acceptance 变体**（`...-acceptance-completion-vtd-deny-all/root.bnd`）。
   用普通 profile 的 bundle，内核能启动但会在 init 里等不到 members，串口停在 `P...8` 之后没输出。
4. **零不是必需但很省事**：`PXE_PROVIDER_DEBUG=1` 时 provider 在串口打 `P a b c d a b c d 5 6 7 8`，
   分别对应 入口 / 读 bundle / 读内核 / 装两个协议 / LoadImage / StartImage，出问题能一眼定位。

## 与内核的关系

这里 `#UD @ 0xB0001` 曾经被误判成"内核不支持被链式启动"。实际不是：

- 内核入口自己用 ELF `.rela` 做重定位（从 0 到实际基址），固件搬不搬都行；
  做过 A/B：跳过内核自身第一跳重定位与不跳过，两种都能跑到 `root-main-thread-exit`。
- 链式启动下子镜像的 `LoadedImage->DeviceHandle` / `FilePath` 是 NULL，
  `ImageBase` 也不是首选基址（实测 `0x3d31000`），内核只从系统表拿东西，不依赖这两者。
- 因此内核不需要为"被父 EFI 应用启动"做任何改动。要改的是 provider。

## 证据

同一份内核，链式启动（File2 取 bundle）与生产基线（SFS 取 bundle）的终端 dump 逐行一致：
`kind=termination` / `reason=root-main-thread-exit` / `boot source available` /
`targets=3 acknowledgements=3`。差别只有 provider 自己的探针字节。
