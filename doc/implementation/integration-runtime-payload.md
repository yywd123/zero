# Integration Runtime Payload 加载契约

## 状态

本文冻结Storage/Manifest Bootstrap之后的第一个userspace test payload迁移增量。范围只覆盖一个固定Ring 3 flat
binary从integration ESP运行时进入现有guest loader；不开放通用文件系统、任意payload选择、production加载或
supervisor按manifest启动。

## 目标

迁移现有`ring3_smoke`，使它不再由kernel `container.S` `.incbin`，同时保持：

- integration profile、case catalog和test count不变；
- guest code仍复制到独立memory object、seal为RX并映射到`0x400000`；
- smoke resource-domain quota、self capability slot和退出语义不变；
- 不同iterations、seed、named injection selection和profile继续复用同一个kernel artifact；
- production EFI不包含、不读取也不登记该payload。

## 固定身份与边界

首版只接受：

```text
payload_id      = ring3-smoke-flat-v1
host ESP path   = /efi/zero/ring3.bin
UEFI path       = \EFI\ZERO\RING3.BIN
format          = x86_64 flat binary, entry at byte 0
maximum bytes   = 64 KiB
guest vaddr     = 0x0000000000400000
```

Payload必须非空，实际长度必须等于manifest声明长度，且长度不超过64 KiB。缺失、空文件、超长、短读、声明长度
失配或固定ID失配均使integration boot fail closed。首版不接受manifest提供路径、entry、virtual address、format或
payload列表。

## Manifest字段

现有bounded KV manifest新增三个必填且不可重复字段：

```text
payload_id=ring3-smoke-flat-v1
payload_size=<decimal bytes>
payload_sha256=<64 lowercase hexadecimal characters>
```

Host writer从实际staged payload计算size和SHA-256。Host parser验证字段、固定ID、size边界和digest格式。Kernel parser
执行相同的语法、ID和size验证，并要求EFI提供的实际payload长度与`payload_size`相等。

SHA-256在本增量中是artifact/evidence identity，不是guest security boundary：runner在启动前验证private ESP snapshot
中的payload digest等于manifest值，生成独立FAT32 image并以raw `readonly=on`启动QEMU，写入receipt和boot dump，
并在QEMU退出后重新计算确认
文件未变化。Kernel不新增密码实现，也不声称抵抗能够替换runner/QEMU进程内存的恶意host；guest信任runner建立的
只读private snapshot。若以后payload
来源离开受控integration runner，必须先增加guest-side authenticated verification并重新review。

## Boot Resource

Manifest继续使用现有`BOOT_RESOURCE_BOOT_PAYLOAD`，但删除只返回EFI pointer的`boot_env_boot_payload()`，统一改用
不暴露provider virtual pointer的physical view：

```c
typedef struct boot_payload_view {
	uintptr_t physical_start;
	size_t byte_length;
	uint64_t page_count;
} boot_payload_view_t;

int boot_env_boot_payload_view(boot_payload_view_t *out_view);
```

Runtime binary使用新的独立资源和同形view：

```text
BOOT_RESOURCE_RUNTIME_PAYLOAD
boot_env_begin_input.runtime_payload
boot_env_runtime_payload_view()
```

两者必须具有独立physical range、length和page count，均由EFI `EfiLoaderData` pages承载并登记为
`BOOT_RESOURCE_NEVER_RECLAIM`。Generic boot environment允许runtime payload为空，production provider保持空值；
`QEMU_INTEGRATION_TEST` EFI provider要求两个固定文件都成功读取。

Runtime payload空值必须是完整零tuple：pointer为NULL、length/physical/page count全为0，且不登记resource。非空tuple
必须全部非零，pointer和physical均页对齐，length不超过`page_count * 4096`，并通过现有resource overlap检查。
Runtime payload resource不得与kernel、command line、manifest、firmware table或final map重叠。该严格tuple规则也
适用于integration manifest boot payload；不再允许length为0但仍保留pointer/pages的半空状态。

## 导入与生命周期

`integration_test_manifest_import_boot_payload()`在canonical physical mapping完成、boot environment仍为BUILDING时一次完成：

```text
obtain manifest physical view
    -> validate complete range is in final direct-map window
    -> convert manifest physical base to canonical higher-half alias
    -> parse manifest
    -> validate fixed payload metadata
    -> obtain boot_env_runtime_payload physical view
    -> validate complete range is in final direct-map window
    -> validate actual length
    -> convert physical page base to canonical higher-half direct-map alias
    -> publish one aggregate runtime state containing config + read-only payload view
```

Canonical handoff之后禁止解引用manifest或runtime payload的EFI identity pointer；两个view都只使用boot environment保存的
page-aligned physical base构造direct-map alias。构造alias前必须使用`paging_physical_range_in_direct_map_window()`验证
`page_count * 4096`完整范围，部分越界、算术溢出或未映射均fail closed。Resource为
`BOOT_RESOURCE_NEVER_RECLAIM`，因此view保持到kernel实例结束，不增加buddy/kmalloc allocation，也不改变integration
page baseline。

所有校验先写入局部candidate，最后只设置一个ready flag；config和payload accessor都先检查该flag。任一步失败不得
发布半状态，且允许修复输入后的重试；只有成功import后重复调用才返回`-EALREADY`。当前BSP单线程时序不要求atomic
指令，若未来允许并发import/accessor则ready必须改为release/acquire发布。Guest test只通过：

```c
const void *integration_test_runtime_payload(size_t *out_length);
```

取得只读view。Accessor在成功import前返回NULL。它不暴露boot resource、physical address、manifest digest或可变
ownership。

## Guest Loader与Supervisor迁移

首个artifact增量中，`common::smoke`先改用runtime payload accessor且从`container.S`删除`ring3_smoke` `.incbin`。
后续已完成的supervisor增量进一步删除kernel direct smoke guest kind和child executable loader路径。当前调用链为：

```text
integration_test_runtime_payload()
    -> common.c: run_supervisor_reclaim()
    -> integration_test_platform_start_supervised_smoke()
    -> payload R-only data mapping
    -> Ring 3 smoke supervisor
    -> shared spawn_transaction/supervisor_runtime
    -> sealed RX smoke child
```

Launcher交付已有supervisor process creator引用，`common.c` consumer等待其DEAD并检查私有teardown；最后put后由各case
有界drain页基线。这里观察普通非root supervisor，不能用root main终态或公开WAIT替代。交付输入仍是原runtime payload。

Kernel只加载固定`ring3_smoke_supervisor` bootstrap artifact；payload memory object按页清零、完整范围seal `NO_WRITE`，只以R
映射且不向supervisor安装memory capability。Supervisor和smoke child使用独立resource domain，child继续保持32-entry
quota及slot 1 domain capability。其他active Ring 3 test images和registry broker保持内嵌。完整契约见
`integration-supervisor-manifest-spawn.md`。

## Build与Runner

Integration Make graph只负责构建，不负责运行staging：

- 正常构建现有`ring3_smoke.bin`为`INTEGRATION_RUNTIME_PAYLOAD_BIN`；
- 从embedded `BIN_OBJS`中拆出runtime payload，kernel ELF、container object和host-test library均不依赖它；
- 不把payload path、size或digest放回CFLAGS、OBJ variant或kernel link输入；
- 不stage `test.mf`/`ring3.bin`（无TEST-PAYLOAD/TEST-MANIFEST，`copy-esp`只复制EFI）；`QEMU_INTEGRATION_TEST=1`下`make build-run/run-only/copy-esp`被拒绝，integration运行全部交给Scaffold runner。

Runner（`debug.py`）拥有运行staging：在私有ESP将EFI复制到`efi/boot/bootx64.efi`、payload复制到`efi/zero/ring3.bin`，并通过`integration_manifest.write`生成`efi/zero/test.mf`。

Runner必须在复制source ESP前确认manifest和payload都存在；在private snapshot中验证manifest声明与payload实际
size/digest；source与snapshot的manifest/payload digest必须分别一致；receipt记录source/snapshot path及SHA-256；
QEMU不得直接挂载目录`vvfat`；runner从private snapshot生成独立FAT32 image、记录完整image SHA-256并以
`format=raw,readonly=on`挂载。运行结束后同时复核snapshot和source manifest/payload未变化。

## Gate

Host与script测试至少覆盖：

- manifest缺失、重复、未知payload字段；
- ID错误、size为0、超限、非十进制或与文件不符；
- digest长度、大小写、非hex和实际hash mismatch；
- boot environment runtime payload pointer/page/overlap验证及独立resource kind；
- import缺少view、长度失配和重复调用不发布半状态。
- canonical handoff后manifest与runtime payload都使用验证过的higher-half alias而不是EFI identity pointer；
- manifest或runtime resource完整page range不在final direct-map window时fail closed；
- supervisor/child独立domain保持32-entry quota、slot 1 domain capability和精确27个quota filler语义。

Static/artifact Gate必须证明：

```text
container.S不再IMPORT_BIN(ring3_smoke)
kernel ELF/EFI不含__ring3_smoke或ring3 smoke bytes
production Make/EFI path不依赖efi/zero/ring3.bin
production libzero.so和zero.efi不含固定UTF-16/ASCII path、payload ID或integration_test_runtime_payload字符串
production libzero.so symbol table不含integration_test_runtime_payload和integration_test_manifest_import_boot_payload
source Gate证明integration_runtime_payload_path与efi_capture_integration_runtime_payload完整位于QEMU_INTEGRATION_TEST条件内
integration Make graph staging固定payload path
runner receipt和boot dump包含独立payload SHA-256
runtime profile inputs仍不进入CFLAGS或OBJ variant
```

QEMU acceptance保持common smoke、focused profiles、active aggregate、panic/timeout和page baseline。至少两组不同manifest
runtime inputs必须证明kernel SHA-256相同而manifest/payload SHA-256分别记录；本增量payload本身固定，因此不同运行的
payload SHA-256应相同。另一个artifact identity Gate必须修改`ring3_smoke.bin`输入后重建ESP staging，并证明kernel
ELF/EFI SHA-256不变；只证明不同manifest值复用kernel不足以关闭build-graph耦合。

## 停止条件

出现以下任一需求时停止实现并重新review：

- 需要第二个runtime payload或manifest选择任意path/entry；
- 需要修改Experimental userspace ABI或test catalog；
- 需要在production EFI读取payload；
- 需要完整VFS、block service、mount、namespace或fd；
- 需要guest-side密码信任、签名或远程来源；
- 需要payload pages在integration结束前回收或跨process共享零拷贝。

## 当前验证证据

- GCC与Clang Host：`45/45`，runtime manifest组覆盖成功发布、重复import、长度失配后重试、缺失view和
  manifest/runtime direct-map范围失败；boot environment组覆盖独立resource、完整零tuple、容量和overlap。
- Smoke supervisor plan组覆盖flat payload长度边界、page roundup、固定单段RX image以及normal child status透传。
- Python manifest/Scaffold：`15/15`，覆盖固定ID、decimal size、lowercase SHA-256、缺失/重复/未知字段和实际文件失配。
- EFI fixed-file loader使用`EFI_FILE_INFO`取得精确大小，按实际页数分配，循环读满后验证EOF并复核metadata；多阶段失败
  释放command line、manifest、runtime payload、RSDP和final-map pages。
- Repository static、production artifact和integration artifact Gate通过；真实payload byte mutation后ESP staging重建，
  kernel ELF/EFI SHA-256保持不变，integration artifact不含`__ring3_smoke`或payload bytes。
- Ring 3 supervisor artifact Gate证明ELF链接共享spawn/supervisor/runtime backend、flat binary与ELF导出一致，并在integration
  kernel/EFI中各精确嵌入一次；active 16轮为`864/864`、pages `138/138`，每轮出现supervisor spawn marker。
- Runner对source ESP、private directory snapshot、FAT32 image回读和运行后完整image分别绑定SHA-256，QEMU以virtio raw
  `readonly=on`挂载；receipt和boot dump分别记录manifest、payload和ESP image identity。
- Endpoint focused与Call focused均`2/2`，pages `138/138`；active aggregate实际执行外置smoke，`864/864`，pages
  `138/138`；production q35 acceptance smoke通过且不读取runtime payload。
