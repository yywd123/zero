bits 64

%include "zero_syscall_numbers.inc"

; 模板 root 映像入口。
;
; 内核启动路径给这个映像的固定启动描述与 production init 完全一致：
; initial_argument0 = bootstrap block vaddr，initial_argument1 = block size。
; 这里刻意不碰 rdi/rsi，让两个参数原样进入 root_template_main。
;
; 只有 ROOT_TEMPLATE=1 时才选择本映像；production init 仍是 root 映像槽的默认 occupant。

section .text.production_init_start
global _start
extern root_template_main

_start:
	call root_template_main
	ud2

section .note.GNU-stack noalloc noexec nowrite progbits
