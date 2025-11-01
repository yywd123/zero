.set pml4_5_addr, 0x8000    //  支持la57时为pml5 否则存放pml4
.set pdpt_addr, 0x9000
.set pml4_addr, 0xa000      //  支持la57时的pml4

.set pmln_flags, 0x3
.set pdpt_flags, 0x83

//  kernel_entry使用ms_abi 避免覆盖rcx rdx的值 他们是参数

.extern kernel_entry
.globl _start
_start:
  push %rcx
  push %rdx

  //  接下来初始化页表(512gb恒等映射)
  mov $pml4_5_addr, %rdi
  xor %rax, %rax
  mov $0x3000 / 8, %rcx
  rep stosq

  mov $pdpt_addr, %rdi
  mov $pdpt_flags, %rax
  xor %rcx, %rcx

1:
  mov %rax, (%rdi, %rcx, 8)
  add $0x40000000, %rax
  inc %rcx
  cmp $512, %rcx
  jne 1b
  
  //  检查LA57是否启用
  mov %cr4, %rax
  test $(1 << 12), %rax
  mov $pml4_5_addr, %rdi  //  fill_pml4的填充目标
  mov %rdi, %rsi          //  加载到cr3中的地址
  jz fill_pml4

  mov $pml4_addr, %rdi
  mov $pml4_5_addr, %rsi

  movq $pml4_addr | pmln_flags, 4088(%rsi) //  (uint64_t [])pml4_5[511] => offset = 8 * 511 = 4088
fill_pml4:
  mov $pdpt_addr | pmln_flags, %rax
  movq %rax, (%rdi)
  movq %rax, 2048(%rdi)  //  (uint64_t [])pml4_5[256] => offset = 8 * 256 = 2048

  mov %rsi, %cr3

  lea 1f(%rip), %rax
  mov $0xffff800000000000, %rbx
  or %rbx, %rax
  jmp *%rax
1:
  pop %rdx
  pop %rcx

  lea stack_top(%rip), %rsp 
  mov %rsp, %rbp

  pushq $0
  jmp kernel_entry

.data

.align 16
stack_bottom: 
  .fill 0x4000, 1, 0xcc
stack_top: