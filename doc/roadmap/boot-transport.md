# Boot 传输：bundle 从哪里来

状态：PROPOSED
关联：`doc/architecture/root-bundle-and-kernel-closure.md`（KARCH-012）、
`src/arch/x86_64/boot/efi/environment.c`

## 原则

传输不进内核。内核只消费"已经在内存里、且通过同一身份校验的字节"；boot_env 负责取字节，
但它目前只实现了"UEFI 文件系统"这一种来源，PXE 下该协议不存在（`loaded_image->device_handle`
是网卡），会直接 `-ENODEV`。

不内嵌 bundle 的理由：固件对单个 image 的大小有实现限制，且 bundle 与 EFI 分开分发更方便。

## 来源（按尝试顺序）

    1  LoadFile2 + LINUX_EFI_INITRD_MEDIA_GUID（vendor 设备路径）
       iPXE / GRUB / systemd-boot 把 bundle 当 initrd 交进来。
       与 LoadFile 的区别：LoadFile 属于 LoadImage 的镜像发现路径，
       LoadFile2 永不被 LoadImage 使用，专给"调用者点名的数据文件"。
       BootPolicy 传 0。先用 BufferSize=0 查询，拿 EFI_BUFFER_TOO_SMALL + 真实长度。
       → 已实现（2026-12-05）

    2  SFS + \EFI\ZERO\ROOT.BND
       USB / HDD / 虚拟介质。已有路径，作为兜底。
       → 已实现

    3  LoadFile + 从 loaded image 设备路径派生的兄弟路径（未实现）
       把最后一个 file 节点换成 ROOT.BND，向"提供本镜像的同一台服务器"要 bundle。
       适用于 HTTP Boot / 固件自带 PXE：不需要额外配置，但依赖该设备驱动认路径。

## 已验证

    ./scaffold build production-vtd-deny-all           PASS（两个 macro 变体都编过）
    ./scaffold debug production-vtd-deny-all-smoke     与改动前逐字节同一序列
                                                       （serial.log 屏蔽 id 后 diff 为空，
                                                        com2.log 332B / serial 1044B 相同，
                                                        都含 root-main-thread-exit）
    → QEMU 里没有 LoadFile2 provider，走的就是 SFS 兜底，行为未变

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

## 端到端 fixture：卡在 EFI 镜像构造（2026-12-05）

自造 provider（`.scratch/pxe-provider/`，未提交）已经写出：读 ROOT.BND → 安装 LoadFile2
（vendor initrd 路径）→ LoadImage + StartImage zero.efi。OVMF 能 LoadImage、入口也执行了
（串口探针字符可证），但随后 `#UD @ RIP=0xB0001`，崩在第一条 Boot Services 调用之前——
是"手工用 objcopy 把 ELF 转成第二个 EFI 应用"的映像布局问题，不是 File2 逻辑。

后续取证（2026-12-05）：分段串口探针显示两个 install 与 load_image 都成功，崩在 StartImage
内部（zero.efi 尚无任何输出）；把被启动对象换成打印一个字符就 exit 的 MINI.EFI 则一切正常。
结构体偏移也逐项核对通过（install=128 / load=200 / start=208 / exit=216）。所以卡点不是
fixture，而是 **zero.efi 不支持被父 EFI 应用链式启动**（很可能依赖自己是固件加载的 image，
例如 ImageBase 固定 0x1000000、LoadedImage->DeviceHandle/FilePath 非空）。

两条后续：改内核入口对"被链式启动"的假设；或改走 iPXE（真 provider，不 chainload）。

## 未验证 / 风险

1. LoadFile2 路径从未真实跑过：需要 iPXE 或 GRUB 提供 initrd，或写一个集成 fixture
   安装 LoadFile2 的 provider。真实 PXE 要在维护者的硬件上跑一次才算证据。
2. `walk` 指针（locate_device_path 前进后的剩余路径）直接当 FilePath 传给 load_file。
   这是按 GRUB 的用法写的，但没有第二份实现对照。
3. open_protocol 没有对应 close_protocol（绑定里没声明）：一次性启动路径可接受，
   但不能复用。
4. 来源 3（派生 LoadFile）未实现：若固件自带 PXE/HTTP Boot 而不用 iPXE/GRUB，
   需要从 loaded image 的设备路径派生兄弟路径。当前不做，理由是 File2 已覆盖
   iPXE/GRUB 这条主路；等真实硬件上确认固件不提供 initrd 再加。
