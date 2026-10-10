bits 64

%include "zero_syscall_numbers.inc"

%if ZERO_PRODUCTION_DEVICE_ACCEPTANCE
section .text.production_member_vga_child
global production_experimental_vga_child_start
global production_experimental_vga_child_end

production_experimental_vga_child_start:
	%define DEVICE_MMIO_MAP 0x7f00010b
	%define DEVICE_MMIO_UNMAP 0x7f00010c
	%define DEVICE_BOOTSTRAP_MAGIC 0x5a444556
	%define DEVICE_BOOTSTRAP_VGA 2
	%define VGA_MAP_ADDRESS 0x0000000000800000
	%define VGA_STATUS_ADDRESS 0x0000000000920000

	cmp dword [rdi], DEVICE_BOOTSTRAP_MAGIC
	jne .vga_bad_bootstrap
	cmp word [rdi + 4], 1
	jne .vga_bad_bootstrap
	cmp word [rdi + 6], DEVICE_BOOTSTRAP_VGA
	jne .vga_bad_bootstrap
	cmp dword [rdi + 8], 64
	jne .vga_bad_bootstrap
	cmp rsi, 64
	jne .vga_bad_bootstrap
	cmp dword [rdi + 12], 0
	jne .vga_bad_bootstrap
	mov r12, [rdi + 16]
	mov r13, [rdi + 40]
	test r12, r12
	jz .vga_bad_bootstrap
	test r13, r13
	jz .vga_bad_bootstrap
	cmp qword [rdi + 24], 0
	jne .vga_bad_bootstrap
	cmp qword [rdi + 32], 0
	jne .vga_bad_bootstrap
	cmp qword [rdi + 48], 0
	jne .vga_bad_bootstrap
	cmp qword [rdi + 56], 0
	jne .vga_bad_bootstrap

	and rsp, -16
	sub rsp, 64
	mov dword [rsp + 0], 64
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], 4096
	mov qword [rsp + 24], VGA_MAP_ADDRESS
	mov qword [rsp + 32], 0x56474101
	mov rax, 0x5155454d555f3031
	mov [rsp + 40], rax
	mov dword [rsp + 48], 3
	mov dword [rsp + 52], 1
	mov qword [rsp + 56], 0
	mov eax, DEVICE_MMIO_MAP
	mov rdi, r13
	mov rsi, rsp
	int 0x80
	test rax, rax
	js .vga_fail_map
	mov r14, rax

	mov r15d, [VGA_MAP_ADDRESS + 4092]
	mov eax, r15d
	xor eax, 0x5aa5c33c
	mov [VGA_MAP_ADDRESS + 4092], eax
	mov edx, [VGA_MAP_ADDRESS + 4092]
	cmp edx, eax
	jne .vga_fail_access
	mov [VGA_MAP_ADDRESS + 4092], r15d
	mov eax, [VGA_MAP_ADDRESS + 4092]
	cmp eax, r15d
	jne .vga_fail_restore
	mov eax, DEVICE_MMIO_UNMAP
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz .vga_fail_unmap
	mov qword [VGA_STATUS_ADDRESS], 1
.vga_wait_release:
	cmp qword [VGA_STATUS_ADDRESS + 8], 1
	je .vga_released
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .vga_wait_release
.vga_released:
	xor ebx, ebx
	jmp .vga_close

.vga_bad_bootstrap:
	mov ebx, 1
	jmp .vga_exit
.vga_fail_map:
	mov ebx, 2
	jmp .vga_close
.vga_fail_access:
	mov ebx, 3
	jmp .vga_restore_unmap
.vga_fail_restore:
	mov ebx, 4
	jmp .vga_unmap
.vga_restore_unmap:
	mov [VGA_MAP_ADDRESS + 4092], r15d
.vga_unmap:
	mov eax, DEVICE_MMIO_UNMAP
	mov rdi, r14
	int 0x80
	jmp .vga_close
.vga_fail_unmap:
	mov ebx, 5
.vga_close:
	mov eax, SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	mov eax, SYSCALL_CAP_CLOSE
	mov rdi, r12
	int 0x80
.vga_exit:
	mov edi, ebx
	mov eax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
production_experimental_vga_child_end:
%endif

section .note.GNU-stack noalloc noexec nowrite progbits