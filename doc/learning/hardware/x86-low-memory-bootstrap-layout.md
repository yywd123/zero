# x86 低端启动内存布局

Zero不把低1 MiB作为普通可管理PMEM。当前只保留AP启动所需的两个受控固定页：`0x6000`承载
trampoline，`0x7000`承载参数区；其余传统PC低内存布局不构成Zero的分配或ownership依据。

### `src/arch/x86_64/bin/ap_boot.nasm`
```
AP_STARTUP_ADDR equ 0x6000
AP_PARAM_CR3 equ 0x7600
AP_PARAM_RSP equ 0x7608
AP_PARAM_JUMPADDR equ 0x7610
```
