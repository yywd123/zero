.equ DT_NULL,           0
.equ DT_RELA,           7
.equ DT_RELASZ,         8
.equ DT_RELAENT,        9
.equ R_X86_64_NONE,     0
.equ R_X86_64_RELATIVE, 8

.struct 0
Elf64_Dyn.d_tag:
  .quad 0
Elf64_Dyn.d_un:
  .quad 0
sizeof_Elf64_Dyn = . - Elf64_Dyn.d_tag

.struct 0
Elf64_Rela.r_offset:
  .quad 0
Elf64_Rela.r_info:
  .quad 0
Elf64_Rela.r_addend:
  .quad 0
sizeof_Elf64_Rela = . - Elf64_Rela.r_offset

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
