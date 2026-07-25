bits 64
org 0x400000

%define SYSCALL_PROCESS_EXIT 3
%define SYSCALL_CAP_CLOSE 4
%define SYSCALL_MEMORY_CREATE 7
%define SYSCALL_MEMORY_SLICE_CREATE 25
%define SYSCALL_ENDPOINT_CREATE 26
%define SYSCALL_ENDPOINT_SEND 27
%define SYSCALL_ENDPOINT_RECEIVE 28
%define SYSCALL_ENDPOINT_SHUTDOWN 29
%define SYSCALL_ENDPOINT_INSPECT 30
%define SYSCALL_WAIT_TOKEN_CREATE 31
%define SYSCALL_WAIT_CANCEL 32

%define CAP_RIGHT_CLOSE (1 << 5)
%define CAP_RIGHT_MEMORY_CREATE_SLICE (1 << 7)
%define CAP_RIGHT_WAIT_CANCEL (1 << 37)
%define CAP_RIGHT_ENDPOINT_SEND (1 << 32)
%define CAP_RIGHT_ENDPOINT_RECEIVE (1 << 33)
%define CAP_RIGHT_ENDPOINT_SHUTDOWN (1 << 34)
%define CAP_RIGHT_ENDPOINT_INSPECT (1 << 35)
%define CAP_ENTRY_DELEGATABLE (1 << 1)
%define MEMORY_PROT_READ (1 << 0)
%define ENDPOINT_SHUTDOWN_SEND (1 << 0)
%define ENDPOINT_STATE_SEND_CLOSED (1 << 0)

start:
	lea rbp, [rsp - 512]
	mov dword [rbp], 56
	mov word [rbp + 4], 1
	mov word [rbp + 6], 0
	mov qword [rbp + 8], 0
	mov qword [rbp + 16], 0
	mov qword [rbp + 24], 0
	mov qword [rbp + 32], 0x1000
	mov dword [rbp + 40], MEMORY_PROT_READ
	mov dword [rbp + 44], CAP_ENTRY_DELEGATABLE
	mov qword [rbp + 48], CAP_RIGHT_CLOSE
	mov dword [rbp + 64], 32
	mov word [rbp + 68], 1
	mov word [rbp + 70], 0
	mov qword [rbp + 72], 0
	mov rax, CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE
	mov [rbp + 80], rax
	mov dword [rbp + 88], 0
	mov dword [rbp + 92], 0
	; endpoint create descriptor at +96
	mov dword [rbp + 96], 64
	mov word [rbp + 100], 1
	mov word [rbp + 102], 0
	mov qword [rbp + 104], 0
	mov dword [rbp + 112], 1
	mov dword [rbp + 116], 8
	mov word [rbp + 120], 0
	mov word [rbp + 122], 0
	mov dword [rbp + 124], 8
	mov qword [rbp + 128], 0
	mov qword [rbp + 136], 0
	mov rax, CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_SHUTDOWN
	mov rdx, CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_ENDPOINT_INSPECT
	or rdx, CAP_RIGHT_CLOSE
	or rax, rdx
	mov [rbp + 144], rax
	mov dword [rbp + 152], 0
	mov dword [rbp + 156], 0
	; endpoint send descriptor and inline bytes at +160
	mov dword [rbp + 160], 88
	mov word [rbp + 164], 1
	mov word [rbp + 166], 0
	mov qword [rbp + 168], 0
	mov qword [rbp + 176], 0
	mov qword [rbp + 184], 0
	mov qword [rbp + 192], 0x1234
	mov qword [rbp + 200], 0x5678
	mov dword [rbp + 208], 9
	mov dword [rbp + 212], 0
	mov dword [rbp + 216], 4
	mov word [rbp + 220], 0
	mov word [rbp + 222], 0
	mov dword [rbp + 224], 0
	mov dword [rbp + 228], 80
	mov qword [rbp + 232], 0
	mov dword [rbp + 240], 0x61746164
	; endpoint inspect descriptor at +248
	mov dword [rbp + 248], 64
	mov word [rbp + 252], 1
	mov word [rbp + 254], 0
	mov qword [rbp + 256], 0
	; endpoint receive descriptor and inline output at +320
	mov dword [rbp + 320], 96
	mov word [rbp + 324], 1
	mov word [rbp + 326], 0
	mov qword [rbp + 328], 0
	mov qword [rbp + 336], 0
	mov qword [rbp + 344], 0
	mov dword [rbp + 352], 8
	mov word [rbp + 356], 0
	mov word [rbp + 358], 0
	mov dword [rbp + 360], 0
	mov dword [rbp + 364], 88
	mov qword [rbp + 368], 0
	mov qword [rbp + 376], 0
	mov qword [rbp + 384], 0
	mov qword [rbp + 392], 0
	mov qword [rbp + 400], 0

	mov rax, SYSCALL_MEMORY_CREATE
	mov rdi, 0x1000
	mov rsi, CAP_RIGHT_MEMORY_CREATE_SLICE | CAP_RIGHT_CLOSE
	mov rdx, CAP_ENTRY_DELEGATABLE
	int 0x80
	test rax, rax
	js failed_1
	mov r12, rax
	mov [rbp + 16], rax

	mov rax, SYSCALL_MEMORY_SLICE_CREATE
	mov rdi, rbp
	int 0x80
	test rax, rax
	js failed_2
	mov r13, rax

	mov rax, SYSCALL_MEMORY_SLICE_CREATE
	lea rdi, [rbp + 1]
	int 0x80
	cmp rax, -22
	jne failed_3

	mov rax, SYSCALL_WAIT_TOKEN_CREATE
	lea rdi, [rbp + 64]
	int 0x80
	test rax, rax
	js failed_4
	mov r14, rax

	mov rdi, rax
	mov rax, SYSCALL_WAIT_CANCEL
	int 0x80
	test rax, rax
	jnz failed_5

	mov rdi, r14
	mov rax, SYSCALL_WAIT_CANCEL
	int 0x80
	cmp rax, -114
	jne failed_6

	mov rdi, r14
	call close_cap

	mov rax, SYSCALL_ENDPOINT_CREATE
	lea rdi, [rbp + 96]
	int 0x80
	test rax, rax
	js failed_7
	mov r15, rax

	mov rax, SYSCALL_ENDPOINT_SEND
	mov rdi, r15
	lea rsi, [rbp + 160]
	int 0x80
	test rax, rax
	jnz failed_8

	mov rax, SYSCALL_ENDPOINT_SEND
	mov rdi, r15
	lea rsi, [rbp + 160]
	int 0x80
	cmp rax, -11
	jne failed_9

	mov rax, SYSCALL_ENDPOINT_INSPECT
	mov rdi, r15
	lea rsi, [rbp + 248]
	int 0x80
	test rax, rax
	jnz failed_10
	cmp word [rbp + 264], 1
	jne failed_13
	cmp dword [rbp + 272], 1
	jne failed_14
	cmp dword [rbp + 276], 1
	jne failed_15
	cmp qword [rbp + 280], 4
	jne failed_16

	mov rax, SYSCALL_ENDPOINT_RECEIVE
	mov rdi, r15
	lea rsi, [rbp + 320]
	int 0x80
	test rax, rax
	jnz failed_17
	cmp qword [rbp + 368], 0x1234
	jne failed_18
	cmp qword [rbp + 376], 0x5678
	jne failed_18
	cmp dword [rbp + 384], 9
	jne failed_18
	cmp dword [rbp + 392], 4
	jne failed_18
	cmp dword [rbp + 408], 0x61746164
	jne failed_18

	mov rax, SYSCALL_ENDPOINT_SHUTDOWN
	mov rdi, r15
	mov rsi, ENDPOINT_SHUTDOWN_SEND
	int 0x80
	test rax, rax
	jnz failed_11
	mov rax, SYSCALL_ENDPOINT_SHUTDOWN
	mov rdi, r15
	mov rsi, ENDPOINT_SHUTDOWN_SEND
	int 0x80
	test rax, rax
	jnz failed_11

	mov rax, SYSCALL_ENDPOINT_INSPECT
	mov rdi, r15
	lea rsi, [rbp + 248]
	int 0x80
	test rax, rax
	jnz failed_12
	test word [rbp + 266], ENDPOINT_STATE_SEND_CLOSED
	jz failed_12

	mov rdi, r15
	call close_cap
	mov rdi, r13
	call close_cap
	mov rdi, r12
	call close_cap

	xor rdi, rdi
	jmp exit

close_cap:
	mov rax, SYSCALL_CAP_CLOSE
	int 0x80
	test rax, rax
	jnz failed_7
	ret

failed_1: mov rdi, 1
	jmp exit
failed_2: mov rdi, 2
	jmp exit
failed_3: mov rdi, 3
	jmp exit
failed_4: mov rdi, 4
	jmp exit
failed_5: mov rdi, 5
	jmp exit
failed_6: mov rdi, 6
	jmp exit
failed_7: mov rdi, 7
	jmp exit
failed_8: mov rdi, 8
	jmp exit
failed_9: mov rdi, 9
	jmp exit
failed_10: mov rdi, rax
	jmp exit
	jmp exit
failed_11: mov rdi, 11
	jmp exit
failed_12: mov rdi, 12
	jmp exit
failed_13: mov rdi, 13
	jmp exit
failed_14: mov rdi, 14
	jmp exit
failed_15: mov rdi, 15
	jmp exit
failed_16: mov rdi, 16
	jmp exit
failed_17: mov rdi, 17
	jmp exit
failed_18: mov rdi, 18

exit:
	mov rax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
