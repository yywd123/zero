# Experimental PCI window ABI epoch 1

状态：`IMPLEMENTED EXPERIMENTAL EPOCH 1`

本文只定义 P2b 的第一片公共面：root 从当前启动的 MCFG allocation 打开一个
PCI 配置空间只读窗口，并取得它的 segment/bus identity。窗口不是 device
authority，也不是通用 physical window；不返回 physical base。

成熟度和复用规则见 `../lifecycle.md`；需求与生命周期见
`../../roadmap/pci-window-tree.md`。

## 1. 对象与权限

公共对象：

    ZERO_ABI_OBJECT_PCI_WINDOW = 30

窗口由 Kernel 从 MCFG allocation 派生，每个对象只对应一个 allocation。
capability 安装给请求打开它的 root；当前切片使用 `CAP_ENTRY_REVOCABLE`，
不使用 `CAP_ENTRY_DELEGATABLE`。

权限：

    RIGHT_DESCRIBE = bit 0
    CAP_RIGHT_CLOSE = 公共 close 权限

当前 epoch 没有 `MAP/UNMAP`；映射、PTE 拆除和 close/authority 吊销在
T-WIN-2 单独冻结，不能根据本 epoch 推断已经存在。

## 2. 系统调用

    PCI_WINDOW_OPEN     0x7f000d00
    PCI_WINDOW_DESCRIBE 0x7f000d01

`OPEN(catalog_handle, window_index)`：

- 调用者必须持有 `DEVICE_DISCOVERY_CATALOG` capability，并具有
  `CATALOG_RIGHT_DESCRIBE_HARDWARE`；
- `window_index` 只是当前启动的 MCFG allocation 选择器，不是稳定的设备
  locator，也不是跨启动身份；
- Kernel 从已经校验的 MCFG 表读取 allocation，不接受调用者提供的物理地址；
- 成功时返回新的窗口 handle；index 不存在返回 `-ENOENT`，MCFG 缺失或损坏
  返回 `-ENODEV`；
- 未持有正确 catalog authority 返回 `-EPERM`。

`DESCRIBE(window_handle, descriptor, capacity, flags)`：

- 需要 `RIGHT_DESCRIBE`；
- `capacity >= sizeof(zero_experimental_pci_window_descriptor_t)`，`flags == 0`；
- 只返回 `segment`、`start_bus`、`end_bus`、`length` 和 `window_index`；
- 不返回 physical base、PCI BDF、BAR 或 device identity。

## 3. 描述符布局

```c
typedef struct zero_experimental_pci_window_descriptor {
    uint32_t size;        /* 32 */
    uint32_t flags;       /* 0 */
    uint16_t segment;
    uint8_t  start_bus;
    uint8_t  end_bus;
    uint64_t length;      /* bus 数 * 1 MiB */
    uint32_t window_index;
    uint32_t reserved;    /* 0 */
} zero_experimental_pci_window_descriptor_t;
```

`length` 由 allocation 的 bus 区间派生；`window_index` 只用于本次启动内
重新打开/诊断，不得作为设备 identity。

## 4. 安全边界

- 窗口只提供只读 config-space 访问的候选；没有写、BAR 编程或 bus master 权限。
- 窗口不创建 device record、claim、IRQ/DMA authority，也不能代替 PCI evidence
  的复核和 publish。
- MCFG allocation 必须已经登记为 protected interval；窗口不把 allocation
  变成可写内存或通用 memory_object。
- 未覆盖的 segment/bus 仍只能由 Kernel 内部路径读取；不得把该路径的结果当作
  用户可见 evidence。
- 读取故障仍可能表现为 `#MC` panic；窗口不是 fault containment。

## 5. 当前验证

- host 负例：`unittests/pci_window_test.c` 覆盖 identity/长度/重叠/范围校验。
- 公共 OPEN/DESCRIBE 已由 ones `pci-window-probe` 在 production EFI/QEMU 中调用；
  probe 通过 catalog DESCRIBE_HARDWARE 打开 index 0，校验 identity 后退出。
- T-WIN-2 未完成，因此不得把本 epoch 描述为“root 已能读 ECAM”。
