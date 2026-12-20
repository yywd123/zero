# Boot 传输：bundle 从哪里来

状态：PROPOSED
关联：`doc/architecture/root-bundle-and-kernel-closure.md`（KARCH-012）、
`src/arch/x86_64/boot/efi/environment.c`

## 原则

传输不进内核。内核只消费"已经在内存里、且通过同一身份校验的字节"；boot_env 负责取字节，
但它目前只实现了"UEFI 文件系统"这一种来源，PXE 下该协议不存在（`loaded_image->device_handle`
是网卡），会直接 `-ENODEV`。

不内嵌 bundle 的理由：固件对单个 image 的大小有实现限制，且 bundle 与 EFI 分开分发更方便。

## 来源（唯一）：LoadFile2 + LINUX_EFI_INITRD_MEDIA_GUID（vendor 设备路径）

       iPXE / GRUB / systemd-boot 把 bundle 当 initrd 交进来。
       与 LoadFile 的区别：LoadFile 属于 LoadImage 的镜像发现路径，
       LoadFile2 永不被 LoadImage 使用，专给"调用者点名的数据文件"。
       BootPolicy 传 0。先用 BufferSize=0 查询，拿 EFI_BUFFER_TOO_SMALL + 真实长度。
       → 已实现（2026-12-05）；2026-12-19 删掉 SFS 兜底后是 production 的唯一来源。

    不再有 SFS 兜底：内核不按固定路径读 `\EFI\ZERO\ROOT.BND`（"SFS 只是固定路径读"）。
    固定路径读取只留在 `QEMU_INTEGRATION_TEST` 构建里读 TEST.MF / RING3.BIN。
    QEMU production lane 用 `tools/dev/pxe_provider` 当 BOOTX64.EFI 装 LoadFile2 递 bundle。

## 已验证

    ./scaffold build production-vtd-deny-all           PASS（两个 macro 变体都编过）
    ./scaffold debug production-vtd-deny-all-smoke     与改动前逐字节同一序列
                                                       （serial.log 屏蔽 id 后 diff 为空，
                                                        com2.log 332B / serial 1044B 相同，
                                                        都含 root-main-thread-exit）
    → QEMU 里没有原生 LoadFile2 provider；production lane 现在用 tools/dev/pxe_provider 当 BOOTX64.EFI

## bundle 认证：契约明写不做

查证结论（不要重复找）：bundle **没有密码学身份校验，这是 KARCH-012 的明确裁决**。

    doc/architecture/root-bundle-and-kernel-closure.md:48
      "Kernel不要求bundle经过签名、外层认证、首验证器或member准入验证"
    :55
      "Seal只证明适用边界内的不可变性，不证明认证"

`root_bundle_index_verify()` 做的是结构验证：magic、尺寸算术、页对齐、段范围、entry 落在
可执行段内。它回答"这份字节是不是一个形状合法的 bundle"，不回答"谁做的"。

因此 PXE 的信任边界就是：**能启动你的人能决定你运行什么**（与 PC 平台一致）。
迁移到 PXE 不降低也不提高这个性质；若要收紧，属于新裁决（需要签名格式、密钥分发与
撤销语义），不在本次范围内。

## 自造件的落点（都可 host 测试）

    include/efi/initrd_path.h             24 字节 vendor+End 路径的唯一构造
    include/efi/load_file2.h              取字节接口
    src/arch/x86_64/boot/efi/load_file2.c 实现（独立 TU，自动进入 host 测试库）
    unittests/efi_initrd_path_test.c      路径逐字节
    unittests/efi_load_file2_test.c       假 boot services：成功 / provider 缺失 /
                                          尺寸越界 / 读回不一致（含 free_pages 被调用）

红证人：去掉 `length > maximum_bytes` 判断 → `host-unittest` 1/4 FAIL；恢复 4/4 PASS。

## 设备路径布局已用 host 测试钉住

`include/efi/initrd_path.h` 的 `efi_initrd_media_path()` 是 boot_env 与测试共用的唯一构造。
`unittests/efi_initrd_path_test.c` 逐字节断言 24 字节布局（Type=0x04/SubType=0x03/Length=20/
GUID 小端 16 字节/End 0x7f 0xff 04 00）、越界不写、缓冲区不足返回 0。

红证人：把 Length 改成 `sizeof(*vendor) - 4` → `host-unittest` 1/4 FAIL；改回 4/4 PASS。

## 端到端 fixture：已跑通（2026-12-05）

`tools/dev/pxe_provider/` 提供替身 provider：读 `\ROOT.BND` → 装 LoadFile2（vendor initrd
路径）→ LoadImage + StartImage zero.efi，让内核走真实的 File2 取字节路径。QEMU 下实测：

    provider 探针 P a b c d a b c d 5 6 7 8
    内核 dump: kind=termination reason=root-main-thread-exit
               boot source available, targets=3 acknowledgements=3

与生产 lane（同样经 pxe_provider 递 bundle）的终端 dump 逐行一致，差别只有 provider 自己的探针字节。

排障结论（都写进了那份 README）：

- `#UD @ RIP=0xB0001` 不是内核问题。objcopy 的 ELF→efi-app 转换不生成可用的 PE `.reloc`，
  静态初始化器里的函数地址原样留成段内偏移（实测 `file2.load_file` = `0x1300`），
  子镜像一调就跳到低地址。改成运行期赋值 `file2.load_file = serve_bundle` 即可。
- 内核本来就支持被链式启动：入口用 ELF `.rela` 自重定位到任意基址，不依赖
  `LoadedImage->DeviceHandle`/`FilePath`（链式启动下两者都是 NULL，实测 ImageBase 0x3d31000）。
  A/B 过：跳过内核第一跳重定位与不跳过，两种都跑到 `root-main-thread-exit`——所以内核侧不需要改动。
- 装 LoadFile2 的句柄必须同时带 device path，否则 `locate_device_path` 找不到。
- bundle 要用 acceptance 变体；普通 profile 的 bundle 会让内核在 init 里等 members 挂住。

## 未验证 / 风险

1. LoadFile2 路径已在 QEMU + 替身 provider 下跑通；真实 iPXE/GRUB 与维护者硬件仍需各跑一次，
   才算传输层的独立证据（替身只证明"内核能消费 File2 交来的字节"）。
2. `walk` 指针（locate_device_path 前进后的剩余路径）直接当 FilePath 传给 load_file。
   这是按 GRUB 的用法写的，但没有第二份实现对照。
3. open_protocol 没有对应 close_protocol（绑定里没声明）：一次性启动路径可接受，
   但不能复用。
4. 来源 3（派生 LoadFile）未实现：若固件自带 PXE/HTTP Boot 而不用 iPXE/GRUB，
   需要从 loaded image 的设备路径派生兄弟路径。当前不做，理由是 File2 已覆盖
   iPXE/GRUB 这条主路；等真实硬件上确认固件不提供 initrd 再加。
