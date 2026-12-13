bits 64

%include "zero_syscall_numbers.inc"
org 0x400000


%define LOCAL_CAP_RIGHT_MEMORY_MAP 1
%define LOCAL_CAP_RIGHT_MEMORY_PROTECT 2
%define LOCAL_CAP_RIGHT_MEMORY_SEAL 4
%define LOCAL_CAP_RIGHT_DUPLICATE 8
%define LOCAL_CAP_RIGHT_TRANSFER 16
%define LOCAL_CAP_RIGHT_CLOSE 32
%define LOCAL_CAP_RIGHT_PROCESS_MAP_MEMORY (1 << 17)
%define LOCAL_CAP_RIGHT_PROCESS_TERMINATE (1 << 19)
%define LOCAL_CAP_RIGHT_PROCESS_INSPECT (1 << 20)
%define LOCAL_CAP_RIGHT_PROCESS_INSTALL_CAPABILITY (1 << 21)
%define CAP_ENTRY_TRANSFERABLE 1
%define CAP_ENTRY_DELEGATABLE 2
%define CAP_OBJECT_MEMORY 1

%define MEMORY_PROT_READ 1
%define MEMORY_SEAL_NO_WRITE 1

start:
	; 为后续跨process DERIVE准备只读、NO_WRITE封印的源对象。
	mov r15, 10
	mov rax, SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_MEMORY_PROTECT | LOCAL_CAP_RIGHT_MEMORY_SEAL | LOCAL_CAP_RIGHT_DUPLICATE | LOCAL_CAP_RIGHT_CLOSE
	mov rdx, CAP_ENTRY_DELEGATABLE
	int 0x80
	test rax, rax
	js failed
	mov r12, rax

	mov r15, 11
	mov rax, SYSCALL_MEMORY_MAP
	mov rdi, r12
	mov rsi, 0x700000
	mov rdx, MEMORY_PROT_READ
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 13
	mov rax, SYSCALL_MEMORY_SEAL
	mov rdi, r12
	xor rsi, rsi
	mov rdx, 4096
	mov r10, MEMORY_SEAL_NO_WRITE
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 20
	; 创建 inert process，并验证跨 process map/derive/move 和 inspect。
	sub rsp, 64
	mov dword [rsp + 0], 64
	mov word [rsp + 4], ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov rax, 0x100000001
	mov [rsp + 16], rax
	mov rax, LOCAL_CAP_RIGHT_PROCESS_MAP_MEMORY | LOCAL_CAP_RIGHT_PROCESS_TERMINATE | LOCAL_CAP_RIGHT_PROCESS_INSPECT | LOCAL_CAP_RIGHT_PROCESS_INSTALL_CAPABILITY | LOCAL_CAP_RIGHT_CLOSE
	mov [rsp + 24], rax
	mov dword [rsp + 32], 0
	mov dword [rsp + 36], 0
	; 退役的 audit cookie 槽位现在是 reserved，必须为零。
	mov qword [rsp + 40], 0
	mov qword [rsp + 48], 1
	mov qword [rsp + 56], 0
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE
	mov rdi, rsp
	int 0x80
	add rsp, 64
	test rax, rax
	js failed
	mov r13, rax

	mov r15, 22
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS
	mov rdi, r12
	mov rsi, r13
	mov rdx, 0x700000
	mov r10, MEMORY_PROT_READ
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 23
	mov rax, SYSCALL_CAP_DERIVE
	mov rdi, r12
	mov rsi, r13
	mov rdx, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor r10, r10
	mov r8, CAP_OBJECT_MEMORY
	int 0x80
	test rax, rax
	js failed

	mov r15, 24
	mov rax, SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_DUPLICATE | LOCAL_CAP_RIGHT_TRANSFER | LOCAL_CAP_RIGHT_CLOSE
	mov rdx, CAP_ENTRY_TRANSFERABLE
	int 0x80
	test rax, rax
	js failed
	mov r14, rax

	mov r15, 25
	; 保留跨MOVE的alias并在转移后关闭；目标capability由INERT终止路径释放。
	mov rax, SYSCALL_CAP_DUPLICATE
	mov rdi, r14
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor edx, edx
	int 0x80
	test rax, rax
	js failed
	mov rbx, rax
	mov rax, SYSCALL_CAP_MOVE
	mov rdi, r14
	mov rsi, r13
	mov rdx, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor r10, r10
	mov r8, CAP_OBJECT_MEMORY
	int 0x80
	test rax, rax
	js failed

	mov rax, SYSCALL_CAP_CLOSE
	mov rdi, rbx
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 26
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE
	mov rdi, r13
	xor rsi, rsi
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 27
	mov rax, SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 28
	mov rax, SYSCALL_MEMORY_UNMAP
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 29
	mov rax, SYSCALL_CAP_CLOSE
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed

	mov rax, SYSCALL_PROCESS_EXIT
	xor rdi, rdi
	int 0x80
	ud2

failed:
	mov rax, SYSCALL_PROCESS_EXIT
	mov rdi, r15
	int 0x80
	ud2
