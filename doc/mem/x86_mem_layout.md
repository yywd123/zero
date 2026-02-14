## 内存布局

### 大部分固定地址放在低地址

![x86低端内存分布图](x86mmap.png)

### src/arch/x86_64/boot/efi_entry.S
```
//  以下三个地址都会完全占用其所在页
.set pgd_addr, 0x8000    //  支持la57时为pml5 否则存放pml4
.set pud_addr, 0x9000
.set p4d_addr, 0xa000    //  支持la57时的pml4
```

### include/efi/efi.h
```
#define EFI_ASCII_LOAD_OPTION_ADDR (0x7800)
#define EFI_ASCII_LOAD_OPTION_MAX_SIZE (0x800)
```

### include/arch/x86_64/kernel/machine_conf.h
```
#define MACHINE_CONF_ADDR (0x7700)
#define MACHINE_CONF_MAX_SIZE (0x100)
```

### src/arch/x86_64/bin/ap_boot.nasm
```
AP_STARTUP_ADDR equ 0x6000
AP_PARAM_CR3 equ 0x7600
AP_PARAM_RSP equ 0x7608
AP_PARAM_JUMPADDR equ 0x7610
```