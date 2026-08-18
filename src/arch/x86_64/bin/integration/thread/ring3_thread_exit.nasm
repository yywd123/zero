BITS 64

%define LOCAL_SYSCALL_DEBUG_WRITE 0
%define LOCAL_SYSCALL_THREAD_YIELD 1
%define LOCAL_SYSCALL_THREAD_EXIT 2

start:
	; The two threads have different stack ranges. Keep a distinct XMM value
	; across a forced context switch to verify eager FXSAVE/FXRSTOR isolation.
	mov rbx, 0x1122334455667788
	mov rcx, 0x00007fffffdf8000
	cmp rsp, rcx
	jae .xstate_ready
	mov rbx, 0x8877665544332211
.xstate_ready:
	movq xmm0, rbx

    mov rax, LOCAL_SYSCALL_DEBUG_WRITE
    lea rdi, [rel message]
    mov rsi, message_end - message
    int 0x80

    mov rax, LOCAL_SYSCALL_THREAD_YIELD
    int 0x80
	movq rax, xmm0
	cmp rax, rbx
	jne xstate_failed

    mov rax, LOCAL_SYSCALL_THREAD_EXIT
    int 0x80

hang:
    hlt
    jmp hang

xstate_failed:
	mov rax, 3                 ; LOCAL_SYSCALL_PROCESS_EXIT
	mov rdi, 77
	int 0x80
	jmp hang

message: db "ring3: multithread worker running", 10
message_end:
