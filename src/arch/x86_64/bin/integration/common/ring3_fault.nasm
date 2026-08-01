bits 64
org 0x400000

start:
	mov rbx, 0xffff800000000000
	mov rax, [rbx]

	mov rax, 3
	mov rdi, 1
	int 0x80
	ud2
