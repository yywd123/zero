# x86 低端启动内存布局

### 大部分固定地址放在低地址

![x86低端内存分布图](../../mem/x86mmap.png)

### src/arch/x86_64/bin/ap_boot.nasm
```
AP_STARTUP_ADDR equ 0x6000
AP_PARAM_CR3 equ 0x7600
AP_PARAM_RSP equ 0x7608
AP_PARAM_JUMPADDR equ 0x7610
```
