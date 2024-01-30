#include <zero/asm.h>

fn(hlt)
  hlt

fn(cli)
  cli
  ret

fn(sti)
  sti
  ret

fn(outb)
  movw %di, %dx
  movb %sil, %al
  outb %al, %dx
  ret

fn(outw)
  movw %di, %dx
  movw %si, %ax
  outw %ax, %dx
  ret

fn(outl)
  movw %di, %dx
  movl %esi, %eax
  outl %eax, %dx
  ret

fn(inb)
  movw %di, %dx
  inb %dx, %al
  ret

fn(inw)
  movw %di, %dx
  inw %dx, %ax
  ret

fn(inl)
  movw %di, %dx
  inl %dx, %eax
  ret

fn(rdmsr)
  movq %rdi, %rcx
  rdmsr
  salq $32, %rdx
  orq %rdx, %rax
  ret

fn(wrmsr)
  movq %rsi, %rdx
  movq %rsi, %rax
  movq %rdi, %rcx
  shrq $32, %rdx
  wrmsr
  ret

fn(rflags)
  pushf
  popq %rax
  ret

fn(invlpg)
  invlpg (%rdi)
  ret
