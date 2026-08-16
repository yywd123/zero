.text

.globl _start
_start:
  lea _DYNAMIC(%rip), %r8
  lea __image_base(%rip), %r9
  lea __dynamic_end(%rip), %rax
  movq %rax, 0x28(%rsp)
  lea __image_link_end(%rip), %rax
  movq %rax, 0x30(%rsp)

  jmp kernel_entry

.section ".text"
.globl bootstrap_higher_half
bootstrap_higher_half:
  movq %rdi, %cr3
  leaq higher_half_trampoline(%rip), %rax
  leaq __kernel_stack_top(%rip), %rsp
  
  addq %rsi, %rax
  addq %rsi, %rsp

  xorq %rbp, %rbp

  lea _DYNAMIC(%rip), %rdi
  lea __dynamic_end(%rip), %rsi
  lea __image_base(%rip), %rdx
  lea __image_link_end(%rip), %rcx
  call *%rax

  hlt

.globl arch_switch_stack_and_call
arch_switch_stack_and_call:
  movq %rdi, %rax
  movq %rdx, %rsp
  andq $-16, %rsp
  xorq %rbp, %rbp
  movq %rsi, %rdi
  call *%rax
  ud2

.section ".bss.stack", "aw", @nobits
.align 16
__kernel_stack_bottom:
  .skip 0x10000
__kernel_stack_top: