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

## 未验证 / 风险

1. LoadFile2 路径从未真实跑过：需要 iPXE 或 GRUB 提供 initrd，或写一个集成 fixture
   安装 LoadFile2 的 provider。真实 PXE 要在维护者的硬件上跑一次才算证据。
2. `walk` 指针（locate_device_path 前进后的剩余路径）直接当 FilePath 传给 load_file。
   这是按 GRUB 的用法写的，但没有第二份实现对照。
3. open_protocol 没有对应 close_protocol（绑定里没声明）：一次性启动路径可接受，
   但不能复用。
4. **bundle 身份校验点仍待查清**：`boot/efi` 与 `root_bundle_index` 里都没有 sha256/digest，
   需要确认"字节到齐 → 校验 → 解析"这条顺序真实成立，且与来源无关。
5. PXE 引入"谁提供字节"（DHCP/TFTP 服务器）的信任问题，必须显式裁决；
   目前没有任何机制把来源绑定到可验证身份上。
