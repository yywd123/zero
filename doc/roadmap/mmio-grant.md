# MMIO grant：把物理窗口交给驱动

状态：`PROPOSED`（形状已定，实现分批）

## 为什么现在做

grant 已经有 PIO（COM2、PS/2 端口）与 IRQ（COM2、键盘、鼠标三条真实线路）。
MMIO 是第三件，也是唯一还停在 claim 的资源种类。它的第一个真实消费者不是假想：
QEMU 的 Bochs VGA（`1234:1111/0x030000`，BAR0 是 linear framebuffer）——既然要往
显存画状态，就不能再靠 claim 的 `MMIO_MAP` 走老路。

## 记录形状

```
CREATE(kind=MMIO, base=物理地址, length=页对齐的窗口长度, rights=MAP|UNMAP)
  base   必须页对齐（4 KiB）
  length 必须非零且为 4 KiB 的整数倍——grant 是**授权范围**，不是事实记录：
         BAR 的原始长度留在 physical_resource_registry 的事实段里，
         授权范围按映射粒度上取整（几乎所有 BAR 本来就是 2 的幂且 ≥4 KiB）
  rights 只允许 MAP/UNMAP 的子集；没有任何权位时 -EINVAL

已实现（host 覆盖）：`resource_grant_test.c` 里有 MMIO 根/leaf、未对齐 base 与
未对齐 length 都被拒的两条用例。
```

与 PIO/IRQ 一致：grant 只描述范围，不描述设备；一台设备的 BAR 可以拆给多个持有者
（拆分仍 DEFERRED，先走两级）。

## MAP / UNMAP

```
MAP(handle, { offset, length, protections, flags, target_va })
  offset/length/target_va 都必须页对齐；offset+length 不出 grant 范围
  protections 必须含 READ；flags 只认 FIXED_NOREPLACE
  cache class **不在请求里**：取自 physical_resource_registry 对该范围记录的事实
  （framebuffer 是写合并/UC 还是 WB，由枚举方的事实决定，不由驱动自报）

UNMAP(handle, { va, length })
  必须与这个 grant 建立的映射逐字节匹配，否则 -EINVAL
```

## 撤销后置条件

与 IRQ 的 `outstanding` 同构：**有活映射时撤根 → `-EBUSY`**。
撤销成功时内核必须把该 grant 建立的映射全部拆掉，不允许留悬空映射——否则用户态还能
继续写一段已经不属于它的物理内存，这比 IRQ 的"少一次中断"严重得多。

## 实现分批

```
M3-a  CREATE(kind=MMIO)：形状校验 + 范围记账（本片）
        host：页对齐 -EINVAL、空权利 -EINVAL、越出父范围 -EPERM、同父重叠 -EBUSY
M3-b  MAP / UNMAP：走 physical_resource_registry 的 lease + address_space mapping
        host：offset/length/target 不对齐、跨范围、重复 va、UNMAP 不匹配
        撤销后置条件：有活映射 -EBUSY；撤后映射被拆（host 观察 unmap 调用）
M3-c  ones 第一个消费者：pci_window_probe 已有 VGA BAR 事实 → CREATE(MMIO) → MAP →
        在显存画东西，用 screendump 取视觉证据（能对着 PNG 说"这是对的"）
```

## 不做

- 拆分 MMIO（BAR 内多窗口给不同持有者）：仍 DEFERRED，重开条件写在
  `resource-grant-contract.md`，需要至少两个真实功能域消费者。
- 写合并的屏障语义：先按平台事实给 cache class，用户态自己负责 flush；
  等真有性能要求时再谈（现在没有性能指标）。
