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
%define LOCAL_CAP_RIGHT_PROCESS_CREATE_THREAD (1 << 16)
%define LOCAL_CAP_RIGHT_PROCESS_TERMINATE (1 << 19)
%define LOCAL_CAP_RIGHT_PROCESS_INSPECT (1 << 20)
%define LOCAL_CAP_RIGHT_PROCESS_INSTALL_CAPABILITY (1 << 21)
%define LOCAL_CAP_RIGHT_QUOTA_DOMAIN_CREATE_PROCESS (1 << 40)
%define LOCAL_CAP_RIGHT_THREAD_START (1 << 24)
%define LOCAL_CAP_RIGHT_THREAD_SUSPEND (1 << 25)
%define LOCAL_CAP_RIGHT_THREAD_TERMINATE (1 << 26)

%define CAP_ENTRY_TRANSFERABLE 1
%define CAP_ENTRY_DELEGATABLE 2
%define CAP_OBJECT_MEMORY 1

%define MEMORY_PROT_READ 1
%define MEMORY_PROT_WRITE 2
%define MEMORY_SEAL_NO_WRITE 1
%define MEMORY_SEAL_EXEC_FINAL 2
%define PROCESS_INERT 1
%define PROCESS_ACTIVE 2

%define THREAD_SUSPENDED 5
%define CHILD_PROGRESS_PARENT 0x720000
%define CHILD_PROGRESS_VALUE 0x5a17c0de
%define CHILD_PROGRESS_BUDGET_NS 1000000000

start:
	; launcher交付只读bootstrap；domain是本process namespace中的实际派生handle。
	mov r9, [rdi + 8]
	; 完全由 ring3 构造并控制一个新 process/thread。
	mov r15, 30
	sub rsp, 64
	mov dword [rsp + 0], 64
	mov word [rsp + 4], ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov [rsp + 16], r9
	mov rax, LOCAL_CAP_RIGHT_PROCESS_CREATE_THREAD | LOCAL_CAP_RIGHT_PROCESS_MAP_MEMORY | LOCAL_CAP_RIGHT_PROCESS_TERMINATE | LOCAL_CAP_RIGHT_PROCESS_INSPECT | LOCAL_CAP_RIGHT_CLOSE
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

	; 在当前地址空间写入子线程代码，再 seal 为 executable 并映射到目标。
	mov r15, 31
	mov rax, SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_MEMORY_PROTECT | LOCAL_CAP_RIGHT_MEMORY_SEAL | LOCAL_CAP_RIGHT_CLOSE
	xor rdx, rdx
	int 0x80
	test rax, rax
	js failed
	mov r12, rax

	mov rax, SYSCALL_MEMORY_MAP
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

	mov rax, SYSCALL_MEMORY_PROTECT
	mov rdi, r12
	mov rsi, MEMORY_PROT_READ
	int 0x80
	test rax, rax
	jnz failed

	mov rax, SYSCALL_MEMORY_SEAL
	mov rdi, r12
	xor rsi, rsi
	mov rdx, 4096
	mov r10, MEMORY_SEAL_EXEC_FINAL
	int 0x80
	test rax, rax
	jnz failed

	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS
	mov rdi, r12
	mov rsi, r13
	mov rdx, 0x400000
	mov r10, MEMORY_PROT_READ | 4
	int 0x80
	test rax, rax
	jnz failed

	; 为目标 thread 创建独立用户栈。
	mov r15, 32
	mov rax, SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, LOCAL_CAP_RIGHT_MEMORY_MAP | LOCAL_CAP_RIGHT_CLOSE
	xor rdx, rdx
	int 0x80
	test rax, rax
	js failed
	mov r14, rax

	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS
	mov rdi, r14
	mov rsi, r13
	mov rdx, 0x7fffffdfc000
	mov r10, MEMORY_PROT_READ | MEMORY_PROT_WRITE
	int 0x80
	test rax, rax
	jnz failed

	; 栈底保留一个对齐的进展字；父进程只读映射，不持额外capability或creator引用。
	mov rax, SYSCALL_MEMORY_MAP
	mov rdi, r14
	mov rsi, CHILD_PROGRESS_PARENT
	mov rdx, MEMORY_PROT_READ
	int 0x80
	test rax, rax
	jnz failed
	cmp qword [CHILD_PROGRESS_PARENT], 0
	jne failed

	; THREAD_CREATE使用当前96字节实验布局。
	mov r15, 33
	sub rsp, 96
	mov dword [rsp + 0], 96
	mov word [rsp + 4], ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov [rsp + 16], r13
	mov qword [rsp + 24], 0x400000
	mov rax, 0x7fffffdfcff0
	mov [rsp + 32], rax
	mov rax, 0x7fffffdfc000
	mov [rsp + 40], rax
	mov qword [rsp + 48], 4096
	mov rax, LOCAL_CAP_RIGHT_THREAD_START | LOCAL_CAP_RIGHT_THREAD_SUSPEND | LOCAL_CAP_RIGHT_THREAD_TERMINATE | LOCAL_CAP_RIGHT_CLOSE
	mov [rsp + 56], rax
	mov dword [rsp + 64], 0
	mov dword [rsp + 68], 0
	mov rax, 0xfeedfacecafebeef
	mov [rsp + 72], rax
	mov rax, 0x7fffffdfc000
	mov [rsp + 80], rax
	mov qword [rsp + 88], 0
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE
	mov rdi, rsp
	int 0x80
	add rsp, 96
	test rax, rax
	js failed
	mov rbx, rax

	; 保留两个token的获取与消费，供子process终止后的私有回收路径覆盖。
	mov r15, 34
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND
	mov rdi, rbx
	int 0x80
	test rax, rax
	js failed
	mov rbp, rax
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND
	mov rdi, rbx
	int 0x80
	test rax, rax
	js failed
	mov r10, rax

	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START
	mov rdi, rbx
	int 0x80
	test rax, rax
	jnz failed

	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME
	mov rdi, rbx
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz failed
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME
	mov rdi, rbx
	mov rsi, r10
	int 0x80
	test rax, rax
	jnz failed

	; 单次yield和READY/RUNNING都不证明执行，先等child写入进展字再请求终止。
	mov r15, 35
	mov rax, SYSCALL_CLOCK_MONOTONIC
	int 0x80
	test rax, rax
	js child_progress_failed
	mov rbp, CHILD_PROGRESS_BUDGET_NS
	add rbp, rax
	jc child_progress_failed
.wait_child_progress:
	mov rax, [CHILD_PROGRESS_PARENT]
	cmp rax, CHILD_PROGRESS_VALUE
	je .child_progress_observed
	test rax, rax
	jne child_progress_failed
	mov rax, SYSCALL_CLOCK_MONOTONIC
	int 0x80
	test rax, rax
	js child_progress_failed
	cmp rax, rbp
	jae child_progress_failed
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	test rax, rax
	jnz child_progress_failed
	jmp .wait_child_progress
.child_progress_observed:
.child_ran:
	; 终止前撤掉观察mapping，保留原stack mapping/ref回收输入。
	mov rax, SYSCALL_MEMORY_UNMAP
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz failed
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE
	mov rdi, rbx
	int 0x80
	test rax, rax
	jnz failed

	mov rax, SYSCALL_CAP_CLOSE
	mov rdi, rbx
	int 0x80
	test rax, rax
	jnz failed
	mov rax, SYSCALL_MEMORY_UNMAP
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed
	mov rax, SYSCALL_CAP_CLOSE
	mov rdi, r12
	int 0x80
	test rax, rax
	jnz failed
	mov rax, SYSCALL_CAP_CLOSE
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz failed
	mov rax, SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed

	mov rax, SYSCALL_PROCESS_EXIT
	xor rdi, rdi
	int 0x80
	ud2

child_progress_failed:
	; 失败也先终止已启动的child，避免遗留yield线程遮蔽phase35与回收证人。
	mov rax, SYSCALL_MEMORY_UNMAP
	mov rdi, r14
	int 0x80
	mov rax, ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE
	mov rdi, rbx
	int 0x80
	jmp failed

failed:
	mov rax, SYSCALL_PROCESS_EXIT
	mov rdi, r15
	int 0x80
	ud2


child_code:
	; 对齐的单次64位store/load沿x86普通共享RAM可见性通信，不传递其它数据。
	mov qword [rsi], CHILD_PROGRESS_VALUE
.yield:
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .yield
child_code_end:
