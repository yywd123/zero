bits 64
org 0x400000

%define LOCAL_SYSCALL_DEBUG_WRITE 0
%define LOCAL_SYSCALL_THREAD_YIELD 1
%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_SYSCALL_CAP_CLOSE 4
%define LOCAL_SYSCALL_CAP_DUPLICATE 5
%define LOCAL_SYSCALL_MEMORY_CREATE 7
%define LOCAL_SYSCALL_MEMORY_MAP 8
%define LOCAL_SYSCALL_LEGACY_PROCESS_CREATE 9
%define LOCAL_SYSCALL_PROCESS_START 10
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE 0x7f000203
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START 0x7f000204
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND 0x7f000205
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME 0x7f000206
%define LOCAL_SYSCALL_MEMORY_UNMAP 15
%define LOCAL_SYSCALL_MEMORY_PROTECT 16
%define LOCAL_SYSCALL_MEMORY_SEAL 17
%define LOCAL_SYSCALL_CAP_DERIVE 18
%define LOCAL_SYSCALL_CAP_MOVE 19
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS 0x7f00020a
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE 0x7f000201
%define LOCAL_SYSCALL_LEGACY_PROCESS_INSPECT 22
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE 0x7f000207
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT 0x7f000208
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE 0x7f000200
%define QEMU_SYSCALL_ABI_PROBE 0x7ffffffe
%define QEMU_SYSCALL_ABI_PROBE_RESULT 0x5a17c0de

%define LOCAL_CAP_RIGHT_MEMORY_MAP 1
%define LOCAL_CAP_RIGHT_MEMORY_PROTECT 2
%define LOCAL_CAP_RIGHT_MEMORY_SEAL 4
%define LOCAL_CAP_RIGHT_DUPLICATE 8
%define LOCAL_CAP_RIGHT_TRANSFER 16
%define LOCAL_CAP_RIGHT_CLOSE 32
%define LOCAL_CAP_RIGHT_PROCESS_MAP_MEMORY (1 << 17)
%define LOCAL_CAP_RIGHT_PROCESS_CREATE_THREAD (1 << 16)
%define LOCAL_CAP_RIGHT_PROCESS_TERMINATE (1 << 19)
%define LOCAL_CAP_RIGHT_PROCESS_INSPECT (1 << 20)
%define LOCAL_CAP_RIGHT_PROCESS_INSTALL_CAPABILITY (1 << 21)
%define LOCAL_CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS (1 << 40)
%define LOCAL_CAP_RIGHT_THREAD_START (1 << 24)
%define LOCAL_CAP_RIGHT_THREAD_SUSPEND (1 << 25)
%define LOCAL_CAP_RIGHT_THREAD_TERMINATE (1 << 26)
%define LOCAL_CAP_RIGHT_THREAD_INSPECT (1 << 27)
%define CAP_ENTRY_TRANSFERABLE 1
%define CAP_ENTRY_DELEGATABLE 2
%define CAP_OBJECT_MEMORY 1

%define MEMORY_PROT_READ 1
%define MEMORY_PROT_WRITE 2
%define MEMORY_SEAL_NO_WRITE 1
%define MEMORY_SEAL_EXEC_FINAL 2
%define PROCESS_INERT 1
%define PROCESS_ACTIVE 2
%define THREAD_READY 2
%define THREAD_RUNNING 3
%define THREAD_SUSPENDED 5

start:
	; 六参数和 callee-saved register sentinel，覆盖 int80 frame 搬运。
	mov rbx, 0x11111111
	mov rbp, 0x22222222
	mov r12, 0x33333333
	mov r13, 0x44444444
	mov r14, 0x55555555
	mov r15, 0x66666666
	mov rax, QEMU_SYSCALL_ABI_PROBE
	mov rdi, 0x1111111111111111
	mov rsi, 0x2222222222222222
	mov rdx, 0x3333333333333333
	mov r10, 0x4444444444444444
	mov r8, 0x5555555555555555
	mov r9, 0x6666666666666666
	int 0x80
	cmp rax, QEMU_SYSCALL_ABI_PROBE_RESULT
	jne failed
	cmp rbx, 0x11111111
	jne failed
	cmp rbp, 0x22222222
	jne failed
	cmp r12, 0x33333333
	jne failed
	cmp r13, 0x44444444
	jne failed
	cmp r14, 0x55555555
	jne failed
	cmp r15, 0x66666666
	jne failed

	mov r15, 1
	mov rax, LOCAL_SYSCALL_DEBUG_WRITE
	lea rdi, [rel entered]
	mov rsi, entered_len
	int 0x80

	mov rax, LOCAL_SYSCALL_THREAD_YIELD
	int 0x80

	mov rax, 0x7fffffff
	int 0x80
	cmp rax, -38
	jne failed

	mov rax, LOCAL_SYSCALL_DEBUG_WRITE
	mov rdi, 0x500000
	mov rsi, 1
	int 0x80
	cmp rax, -14
	jne failed

	mov rax, LOCAL_SYSCALL_DEBUG_WRITE
	lea rdi, [rel resumed]
	mov rsi, resumed_len
	int 0x80

	; 创建、映射、保护、seal、取消映射并关闭 memory capability。
	mov r15, 10
	mov rax, LOCAL_SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_MEMORY_PROTECT | LOCAL_CAP_RIGHT_MEMORY_SEAL | LOCAL_CAP_RIGHT_DUPLICATE | LOCAL_CAP_RIGHT_CLOSE
	mov rdx, CAP_ENTRY_DELEGATABLE
	int 0x80
	test rax, rax
	js failed
	mov r12, rax

	mov r15, 11
	mov rax, LOCAL_SYSCALL_MEMORY_MAP
	mov rdi, r12
	mov rsi, 0x700000
	mov rdx, MEMORY_PROT_READ | MEMORY_PROT_WRITE
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 12
	mov rax, LOCAL_SYSCALL_MEMORY_PROTECT
	mov rdi, r12
	mov rsi, MEMORY_PROT_READ
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 13
	mov rax, LOCAL_SYSCALL_MEMORY_SEAL
	mov rdi, r12
	xor rsi, rsi
	mov rdx, 4096
	mov r10, MEMORY_SEAL_NO_WRITE
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 14
	mov rax, LOCAL_SYSCALL_MEMORY_PROTECT
	mov rdi, r12
	mov rsi, MEMORY_PROT_READ | MEMORY_PROT_WRITE
	int 0x80
	cmp rax, -1
	jne failed

	; Retired construction factory is an ENOSYS tombstone.
	mov r15, 20
	mov rax, LOCAL_SYSCALL_LEGACY_PROCESS_CREATE
	int 0x80
	cmp rax, -38
	jne failed

	; 创建 inert process，并验证跨 process map/derive/move 和 inspect。
	sub rsp, 64
	mov dword [rsp + 0], 64
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov rax, 0x100000001
	mov [rsp + 16], rax
	mov rax, LOCAL_CAP_RIGHT_PROCESS_MAP_MEMORY | LOCAL_CAP_RIGHT_PROCESS_TERMINATE | LOCAL_CAP_RIGHT_PROCESS_INSPECT | LOCAL_CAP_RIGHT_PROCESS_INSTALL_CAPABILITY | LOCAL_CAP_RIGHT_CLOSE
	mov [rsp + 24], rax
	mov dword [rsp + 32], 0
	mov dword [rsp + 36], 0
	mov qword [rsp + 40], 0x20
	mov qword [rsp + 48], 1
	mov qword [rsp + 56], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE
	mov rdi, rsp
	int 0x80
	add rsp, 64
	test rax, rax
	js failed
	mov r13, rax

	mov r15, 21
	; Retired construction syscall remains an ENOSYS tombstone.
	mov rax, LOCAL_SYSCALL_PROCESS_START
	mov rdi, r13
	int 0x80
	cmp rax, -38
	jne failed
	; Descriptor pointer faults are reported before any kernel dereference.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE
	mov rdi, 0x500000
	int 0x80
	cmp rax, -14
	jne failed
	mov rax, LOCAL_SYSCALL_LEGACY_PROCESS_INSPECT
	mov rdi, r13
	int 0x80
	cmp rax, -38
	jne failed

	mov r15, 22
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS
	mov rdi, r12
	mov rsi, r13
	mov rdx, 0x700000
	mov r10, MEMORY_PROT_READ
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 23
	mov rax, LOCAL_SYSCALL_CAP_DERIVE
	mov rdi, r12
	mov rsi, r13
	mov rdx, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor r10, r10
	mov r8, CAP_OBJECT_MEMORY
	int 0x80
	test rax, rax
	js failed

	mov r15, 24
	mov rax, LOCAL_SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_DUPLICATE | LOCAL_CAP_RIGHT_TRANSFER | LOCAL_CAP_RIGHT_CLOSE
	mov rdx, CAP_ENTRY_TRANSFERABLE
	int 0x80
	test rax, rax
	js failed
	mov r14, rax

	mov r15, 25
	; Fill the shared resource-domain cap-entry quota. The next duplicate must
	; fail with EDQUOT, while MOVE into another process in the same domain is
	; net-zero and must still succeed.
	sub rsp, 2048
	xor ebx, ebx
.fill_cap_quota:
	mov rax, LOCAL_SYSCALL_CAP_DUPLICATE
	mov rdi, r14
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor edx, edx
	int 0x80
	test rax, rax
	js .cap_quota_full
	mov [rsp + rbx * 8], rax
	inc ebx
	cmp ebx, 256
	jb .fill_cap_quota
	jmp failed
.cap_quota_full:
	cmp rax, -122
	jne failed
	cmp ebx, 27
	jne failed
	mov rax, LOCAL_SYSCALL_CAP_MOVE
	mov rdi, r14
	mov rsi, r13
	mov rdx, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor r10, r10
	mov r8, CAP_OBJECT_MEMORY
	int 0x80
	test rax, rax
	js failed
	dec ebx
.close_cap_fillers:
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, [rsp + rbx * 8]
	int 0x80
	test rax, rax
	jnz failed
	dec ebx
	jns .close_cap_fillers
	add rsp, 2048

	mov r15, 26
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE
	mov rdi, r13
	xor rsi, rsi
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 27
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 28
	mov rax, LOCAL_SYSCALL_MEMORY_UNMAP
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed

	mov r15, 29
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed

	; 完全由 ring3 构造并控制一个新 process/thread。
	mov r15, 30
	sub rsp, 64
	mov dword [rsp + 0], 64
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov rax, 0x100000001
	mov [rsp + 16], rax
	mov rax, LOCAL_CAP_RIGHT_PROCESS_CREATE_THREAD | LOCAL_CAP_RIGHT_PROCESS_MAP_MEMORY | LOCAL_CAP_RIGHT_PROCESS_TERMINATE | LOCAL_CAP_RIGHT_PROCESS_INSPECT | LOCAL_CAP_RIGHT_CLOSE
	mov [rsp + 24], rax
	mov dword [rsp + 32], 0
	mov dword [rsp + 36], 0
	mov qword [rsp + 40], 0x30
	mov qword [rsp + 48], 1
	mov qword [rsp + 56], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE
	mov rdi, rsp
	int 0x80
	add rsp, 64
	test rax, rax
	js failed
	mov r13, rax

	; 在当前地址空间写入子线程代码，再 seal 为 executable 并映射到目标。
	mov r15, 31
	mov rax, LOCAL_SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_MEMORY_PROTECT | LOCAL_CAP_RIGHT_MEMORY_SEAL | LOCAL_CAP_RIGHT_CLOSE
	xor rdx, rdx
	int 0x80
	test rax, rax
	js failed
	mov r12, rax

	mov rax, LOCAL_SYSCALL_MEMORY_MAP
	mov rdi, r12
	mov rsi, 0x710000
	mov rdx, MEMORY_PROT_READ | MEMORY_PROT_WRITE
	int 0x80
	test rax, rax
	jnz failed

	mov rdi, 0x710000
	lea rsi, [rel child_code]
	mov rcx, child_code_end - child_code
	rep movsb

	mov rax, LOCAL_SYSCALL_MEMORY_PROTECT
	mov rdi, r12
	mov rsi, MEMORY_PROT_READ
	int 0x80
	test rax, rax
	jnz failed

	mov rax, LOCAL_SYSCALL_MEMORY_SEAL
	mov rdi, r12
	xor rsi, rsi
	mov rdx, 4096
	mov r10, MEMORY_SEAL_EXEC_FINAL
	int 0x80
	test rax, rax
	jnz failed

	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS
	mov rdi, r12
	mov rsi, r13
	mov rdx, 0x400000
	mov r10, MEMORY_PROT_READ | 4
	int 0x80
	test rax, rax
	jnz failed

	; 为目标 thread 创建独立用户栈。
	mov r15, 32
	mov rax, LOCAL_SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor rdx, rdx
	int 0x80
	test rax, rax
	js failed
	mov r14, rax

	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS
	mov rdi, r14
	mov rsi, r13
	mov rdx, 0x7fffffdfc000
	mov r10, MEMORY_PROT_READ | MEMORY_PROT_WRITE
	int 0x80
	test rax, rax
	jnz failed

	; Current thread-create request is one 96-byte epoch layout.
	mov r15, 33
	sub rsp, 96
	mov dword [rsp + 0], 96
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov [rsp + 16], r13
	mov qword [rsp + 24], 0x400000
	mov rax, 0x7fffffdfcff0
	mov [rsp + 32], rax
	mov rax, 0x7fffffdfc000
	mov [rsp + 40], rax
	mov qword [rsp + 48], 4096
	mov rax, LOCAL_CAP_RIGHT_THREAD_START | LOCAL_CAP_RIGHT_THREAD_SUSPEND | LOCAL_CAP_RIGHT_THREAD_TERMINATE | LOCAL_CAP_RIGHT_THREAD_INSPECT | LOCAL_CAP_RIGHT_CLOSE
	mov [rsp + 56], rax
	mov dword [rsp + 64], 0
	mov dword [rsp + 68], 0
	mov rax, 0xfeedfacecafebeef
	mov [rsp + 72], rax
	mov qword [rsp + 80], 0
	mov qword [rsp + 88], 0
	; Short, unknown epoch and unknown flags are rejected.
	mov dword [rsp + 0], 95
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE
	mov rdi, rsp
	int 0x80
	cmp rax, -22
	jne failed
	mov dword [rsp + 0], 96
	mov word [rsp + 4], 3
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE
	mov rdi, rsp
	int 0x80
	cmp rax, -93
	jne failed
	mov word [rsp + 4], 1
	mov word [rsp + 6], 1
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE
	mov rdi, rsp
	int 0x80
	cmp rax, -22
	jne failed
	mov word [rsp + 6], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE
	mov rdi, rsp
	int 0x80
	add rsp, 96
	test rax, rax
	js failed
	mov rbx, rax

	; 两个 token 必须都释放后才允许首次运行。
	mov r15, 34
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND
	mov rdi, rbx
	int 0x80
	test rax, rax
	js failed
	mov rbp, rax
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND
	mov rdi, rbx
	int 0x80
	test rax, rax
	js failed
	mov r10, rax

	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START
	mov rdi, rbx
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_SYSCALL_LEGACY_PROCESS_INSPECT
	mov rdi, r13
	int 0x80
	cmp rax, -38
	jne failed
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT
	mov rdi, rbx
	int 0x80
	cmp rax, THREAD_SUSPENDED
	jne failed

	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME
	mov rdi, rbx
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT
	mov rdi, rbx
	int 0x80
	cmp rax, THREAD_SUSPENDED
	jne failed
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME
	mov rdi, rbx
	mov rsi, r10
	int 0x80
	test rax, rax
	jnz failed

	; 让子线程至少获得一次调度，再从 ring3 请求安全点终止。
	mov r15, 35
	mov rax, LOCAL_SYSCALL_THREAD_YIELD
	int 0x80
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT
	mov rdi, rbx
	int 0x80
	cmp rax, THREAD_READY
	je .child_ran
	cmp rax, THREAD_RUNNING
	jne failed
.child_ran:
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE
	mov rdi, rbx
	int 0x80
	test rax, rax
	jnz failed

	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, rbx
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_SYSCALL_MEMORY_UNMAP
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_SYSCALL_DEBUG_WRITE
	lea rdi, [rel child_done]
	mov rsi, child_done_len
	int 0x80

	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	xor rdi, rdi
	int 0x80
	ud2

failed:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	mov rdi, r15
	int 0x80
	ud2

entered: db "ring3: entered user mode", 10
entered_len equ $ - entered
resumed: db "ring3: resumed after yield", 10
resumed_len equ $ - resumed

child_code:
	mov rax, LOCAL_SYSCALL_THREAD_YIELD
	int 0x80
	jmp child_code
child_code_end:

child_done: db "ring3: thread-control probe passed", 10
child_done_len equ $ - child_done
