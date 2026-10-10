BITS 64

%include "zero_syscall_numbers.inc"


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

    ; 普通guest没有bootstrap日志授权，合法用户输入也必须被拒绝。
    mov rax, SYSCALL_DEBUG_WRITE
    lea rdi, [rel message]
    mov rsi, message_end - message
    int 0x80
    cmp rax, -SYSCALL_EPERM
    jne debug_authorization_failed

    mov rax, SYSCALL_THREAD_YIELD
    int 0x80
	movq rax, xmm0
	cmp rax, rbx
	jne xstate_failed

    mov rax, SYSCALL_THREAD_EXIT
    int 0x80

hang:
    hlt
    jmp hang

xstate_failed:
	mov rax, SYSCALL_PROCESS_EXIT                 ; SYSCALL_PROCESS_EXIT
	mov rdi, 77
	int 0x80
	jmp hang

debug_authorization_failed:
    mov rax, SYSCALL_PROCESS_EXIT
    mov rdi, 78
    int 0x80
    jmp hang

message: db "ring3: multithread worker running", 10
message_end:
