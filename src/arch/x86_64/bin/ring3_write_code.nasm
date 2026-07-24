bits 64
org 0x400000

start:
	mov byte [0x400000], 0x90

	mov rax, 3
	mov rdi, 1
	int 0x80
	ud2
