bits 64
org 0x400000

start:
	sub rsp, 16
	mov byte [rsp], 0xc3
	call rsp

	mov rax, 3
	mov rdi, 1
	int 0x80
	ud2
