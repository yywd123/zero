BITS 64
ORG 0x400000

%define SYSCALL_THREAD_YIELD 1
%define SYSCALL_PROCESS_EXIT 3
%define SYSCALL_CAP_CLOSE 4
%define SYSCALL_MEMORY_CREATE 7
%define SYSCALL_MEMORY_MAP 8
%define SYSCALL_THREAD_CREATE 11
%define SYSCALL_THREAD_START 12
%define SYSCALL_MEMORY_PROTECT 16
%define SYSCALL_MEMORY_SEAL 17
%define SYSCALL_CAP_DERIVE 18
%define SYSCALL_MEMORY_MAP_PROCESS 20
%define SYSCALL_PROCESS_TERMINATE 21
%define SYSCALL_ENDPOINT_CREATE 26
%define SYSCALL_ENDPOINT_SEND 27
%define SYSCALL_ENDPOINT_RECEIVE 28
%define SYSCALL_ENDPOINT_INSPECT 30
%define SYSCALL_PROCESS_CREATE_V2 36
%define SYSCALL_PROCESS_WAIT 37

%define CAP_RIGHT_MEMORY_MAP (1 << 0)
%define CAP_RIGHT_MEMORY_PROTECT (1 << 1)
%define CAP_RIGHT_MEMORY_SEAL (1 << 2)
%define CAP_RIGHT_DUPLICATE (1 << 3)
%define CAP_RIGHT_CLOSE (1 << 5)
%define CAP_RIGHT_PROCESS_CREATE_THREAD (1 << 16)
%define CAP_RIGHT_PROCESS_MAP_MEMORY (1 << 17)
%define CAP_RIGHT_PROCESS_TERMINATE (1 << 19)
%define CAP_RIGHT_PROCESS_INSPECT (1 << 20)
%define CAP_RIGHT_PROCESS_INSTALL_CAPABILITY (1 << 21)
%define CAP_RIGHT_THREAD_START (1 << 24)
%define CAP_RIGHT_THREAD_TERMINATE (1 << 26)
%define CAP_RIGHT_ENDPOINT_SEND (1 << 32)
%define CAP_RIGHT_ENDPOINT_RECEIVE (1 << 33)
%define CAP_RIGHT_ENDPOINT_SHUTDOWN (1 << 34)
%define CAP_RIGHT_ENDPOINT_INSPECT (1 << 35)
%define CAP_RIGHT_PROCESS_WAIT (1 << 38)
%define CAP_RIGHT_PROCESS_BIND_LIFETIME (1 << 42)
%define CAP_ENTRY_DELEGATABLE (1 << 1)

%define MEMORY_READ 1
%define MEMORY_WRITE 2
%define MEMORY_EXEC 4
%define MEMORY_SEAL_EXEC_FINAL 2
%define DOMAIN_HANDLE 0x100000001
%define CONTROL 0x600000
%define CHILD_SOURCE 0x710000
%define CHILD_STACK 0x7fffffdfc000

start:
	and rsp, -16
	sub rsp, 512
	mov rbp, rsp

	; Build one immutable role payload and map it into every child.
	mov rax, SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
	or rsi, CAP_RIGHT_MEMORY_SEAL | CAP_RIGHT_CLOSE
	xor rdx, rdx
	int 0x80
	test rax, rax
	js fail_1
	mov r12, rax
	mov rax, SYSCALL_MEMORY_MAP
	mov rdi, r12
	mov rsi, CHILD_SOURCE
	mov rdx, MEMORY_READ | MEMORY_WRITE
	int 0x80
	test rax, rax
	jnz fail_2
	mov rdi, CHILD_SOURCE
	lea rsi, [rel child_code]
	mov rcx, child_code_end - child_code
	rep movsb
	mov rax, SYSCALL_MEMORY_PROTECT
	mov rdi, r12
	mov rsi, MEMORY_READ
	int 0x80
	test rax, rax
	jnz fail_3
	mov rax, SYSCALL_MEMORY_SEAL
	mov rdi, r12
	xor rsi, rsi
	mov rdx, 4096
	mov r10, MEMORY_SEAL_EXEC_FINAL
	int 0x80
	test rax, rax
	jnz fail_4

	; Provider 1.
	mov rdi, 0x1001
	call create_process
	test rax, rax
	js fail_5
	mov r13, rax
	mov rdi, r13
	call map_child_image_stack
	test rax, rax
	jnz fail_6
	mov rdi, r13
	call create_owned_endpoint
	test rax, rax
	js fail_7
	mov r14, rax
	; A distinct owner-bound lease endpoint, derived only to the provider.
	mov rdi, r13
	call create_owned_endpoint
	test rax, rax
	js fail_7
	mov [CONTROL + 136], rax
	mov rdi, rax
	mov rsi, r13
	mov rdx, CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_SHUTDOWN
	call derive_cap
	test rax, rax
	js fail_8
	mov [CONTROL + 144], rax
	mov rdi, r14
	mov rsi, r13
	mov rdx, CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_ENDPOINT_SHUTDOWN
	call derive_cap
	test rax, rax
	js fail_8
	mov r8, rax
	mov rdi, r13
	mov rsi, 1
	mov rdx, r8
	call create_thread_v2
	test rax, rax
	js fail_9
	mov r15, rax

	; Client, with an independently installed SEND capability.
	mov rdi, 0x2001
	call create_process
	test rax, rax
	js fail_10
	mov rbx, rax
	mov rdi, rbx
	call map_child_image_stack
	test rax, rax
	jnz fail_11
	mov rdi, rbx
	mov rsi, 2
	xor rdx, rdx
	call create_thread_v2
	test rax, rax
	js fail_13
	mov [CONTROL + 128], rax

	; Pre-start rollback child: its role would write CONTROL+120 if run.
	mov rdi, 0x3001
	call create_process
	test rax, rax
	js fail_14
	mov [CONTROL + 48], rax
	mov rdi, rax
	call map_child_image_stack
	test rax, rax
	jnz fail_15
	mov rdi, [CONTROL + 48]
	mov rsi, 3
	xor rdx, rdx
	call create_thread_v2
	test rax, rax
	js fail_16
	mov [CONTROL + 56], rax
	mov rax, SYSCALL_PROCESS_TERMINATE
	mov rdi, [CONTROL + 48]
	mov rsi, 55
	int 0x80
	test rax, rax
	jnz fail_17
	mov rdi, [CONTROL + 48]
	call wait_process
	test rax, rax
	jnz fail_18
	mov rax, SYSCALL_THREAD_START
	mov rdi, [CONTROL + 56]
	int 0x80
	test rax, rax
	jns fail_19
	cmp qword [CONTROL + 120], 0
	jne fail_20

	; Send a real registry common header through an endpoint to the broker worker.
	call create_wire_endpoint
	test rax, rax
	js fail_20
	mov [CONTROL + 168], rax
	mov rdi, rax
	call send_wire_publish
	test rax, rax
	jnz fail_20

	; Publish handles to the trusted integration broker harness.
	mov [CONTROL + 8], r13
	mov [CONTROL + 16], rbx
	mov [CONTROL + 24], r14
	mov qword [CONTROL + 32], 0
	mov [CONTROL + 40], r8
	mov qword [CONTROL + 0], 1
.wait_go1:
	cmp qword [CONTROL + 64], 1
	je .go1
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_go1
.go1:
	mov rax, SYSCALL_THREAD_START
	mov rdi, r15
	int 0x80
	test rax, rax
	jnz fail_21
	mov rax, SYSCALL_THREAD_START
	mov rdi, [CONTROL + 128]
	int 0x80
	test rax, rax
	jnz fail_22
	mov rdi, r13
	call wait_process
	test rax, rax
	jnz fail_23
	mov rdi, rbx
	call wait_process
	test rax, rax
	jnz fail_24
	mov qword [CONTROL + 72], 1

	; Restart process gets a fresh owner-bound listener and generation externally.
	mov rdi, 0x1002
	call create_process
	test rax, rax
	js fail_25
	mov r13, rax
	mov rdi, r13
	call map_child_image_stack
	test rax, rax
	jnz fail_26
	mov rdi, r13
	call create_owned_endpoint
	test rax, rax
	js fail_27
	mov r14, rax
	mov rdi, r13
	call create_owned_endpoint
	test rax, rax
	js fail_27
	mov [CONTROL + 152], rax
	mov rdi, rax
	mov rsi, r13
	mov rdx, CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_SHUTDOWN
	call derive_cap
	test rax, rax
	js fail_28
	mov [CONTROL + 160], rax
	mov rdi, r14
	mov rsi, r13
	mov rdx, CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_ENDPOINT_SHUTDOWN
	call derive_cap
	test rax, rax
	js fail_28
	mov r8, rax
	mov rdi, r13
	mov rsi, 1
	mov rdx, r8
	call create_thread_v2
	test rax, rax
	js fail_29
	mov r15, rax
	mov [CONTROL + 80], r13
	mov [CONTROL + 88], r14
	mov qword [CONTROL + 96], 1
.wait_go2:
	cmp qword [CONTROL + 104], 1
	je .go2
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_go2
.go2:
	mov rax, SYSCALL_THREAD_START
	mov rdi, r15
	int 0x80
	test rax, rax
	jnz fail_30
	mov rax, SYSCALL_PROCESS_TERMINATE
	mov rdi, r13
	mov rsi, 66
	int 0x80
	test rax, rax
	jnz fail_31
	mov rdi, r13
	call wait_process
	test rax, rax
	jnz fail_32
	mov qword [CONTROL + 112], 1
	xor edi, edi
	jmp exit

create_process:
	; audit cookie is supplied in RDI.
	mov dword [rbp + 0], 64
	mov word [rbp + 4], 1
	mov word [rbp + 6], 0
	mov qword [rbp + 8], 0
	mov rax, DOMAIN_HANDLE
	mov [rbp + 16], rax
	mov rax, CAP_RIGHT_PROCESS_CREATE_THREAD | CAP_RIGHT_PROCESS_MAP_MEMORY
	or rax, CAP_RIGHT_PROCESS_TERMINATE | CAP_RIGHT_PROCESS_INSPECT
	mov rcx, CAP_RIGHT_PROCESS_INSTALL_CAPABILITY | CAP_RIGHT_PROCESS_WAIT
	or rax, rcx
	mov rcx, CAP_RIGHT_PROCESS_BIND_LIFETIME | CAP_RIGHT_CLOSE
	or rax, rcx
	mov [rbp + 24], rax
	mov dword [rbp + 32], CAP_ENTRY_DELEGATABLE
	mov dword [rbp + 36], 0
	mov [rbp + 40], rdi
	mov qword [rbp + 48], 1
	mov qword [rbp + 56], 0
	mov rax, SYSCALL_PROCESS_CREATE_V2
	mov rdi, rbp
	int 0x80
	ret

map_child_image_stack:
	push rdi
	mov rax, SYSCALL_MEMORY_MAP_PROCESS
	mov rdi, r12
	mov rsi, [rsp]
	mov rdx, 0x400000
	mov r10, MEMORY_READ | MEMORY_EXEC
	int 0x80
	test rax, rax
	jnz .map_done
	mov rax, SYSCALL_MEMORY_CREATE
	mov rdi, 4096
	mov rsi, CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE
	xor rdx, rdx
	int 0x80
	test rax, rax
	js .map_done
	mov r11, rax
	mov rax, SYSCALL_MEMORY_MAP_PROCESS
	mov rdi, r11
	mov rsi, [rsp]
	mov rdx, CHILD_STACK
	mov r10, MEMORY_READ | MEMORY_WRITE
	int 0x80
.map_done:
	add rsp, 8
	ret

create_owned_endpoint:
	; owner process handle in RDI.
	mov dword [rbp + 128], 80
	mov word [rbp + 132], 2
	mov word [rbp + 134], 0
	mov qword [rbp + 136], 0
	mov dword [rbp + 144], 4
	mov dword [rbp + 148], 64
	mov word [rbp + 152], 0
	mov word [rbp + 154], 0
	mov dword [rbp + 156], 256
	mov qword [rbp + 160], 0
	mov qword [rbp + 168], 0
	mov rax, CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_RECEIVE
	mov rcx, CAP_RIGHT_ENDPOINT_SHUTDOWN | CAP_RIGHT_ENDPOINT_INSPECT
	or rax, rcx
	or rax, CAP_RIGHT_DUPLICATE | CAP_RIGHT_CLOSE
	mov [rbp + 176], rax
	mov dword [rbp + 184], CAP_ENTRY_DELEGATABLE
	mov dword [rbp + 188], 0
	mov rax, DOMAIN_HANDLE
	mov [rbp + 192], rax
	mov [rbp + 200], rdi
	mov rax, SYSCALL_ENDPOINT_CREATE
	lea rdi, [rbp + 128]
	int 0x80
	ret

derive_cap:
	mov rax, SYSCALL_CAP_DERIVE
	; RDI source, RSI target process, RDX rights.
	xor r10, r10
	int 0x80
	ret

create_thread_v2:
	; RDI process, RSI role, RDX child-local endpoint.
	mov dword [rbp + 224], 96
	mov word [rbp + 228], 2
	mov word [rbp + 230], 0
	mov qword [rbp + 232], 0
	mov [rbp + 240], rdi
	mov qword [rbp + 248], 0x400000
	mov rax, CHILD_STACK + 4080
	mov [rbp + 256], rax
	mov rax, CHILD_STACK
	mov [rbp + 264], rax
	mov qword [rbp + 272], 4096
	mov rax, CAP_RIGHT_THREAD_START | CAP_RIGHT_THREAD_TERMINATE | CAP_RIGHT_CLOSE
	mov [rbp + 280], rax
	mov dword [rbp + 288], 0
	mov dword [rbp + 292], 0
	mov [rbp + 296], rsi
	mov [rbp + 304], rdx
	mov qword [rbp + 312], 0
	mov rax, SYSCALL_THREAD_CREATE
	lea rdi, [rbp + 224]
	int 0x80
	ret

wait_process:
	mov dword [rbp + 336], 112
	mov word [rbp + 340], 1
	mov word [rbp + 342], 0
	mov qword [rbp + 344], 0
	mov qword [rbp + 352], -1
	mov qword [rbp + 360], 0
	mov rax, SYSCALL_PROCESS_WAIT
	lea rsi, [rbp + 336]
	int 0x80
	ret

create_wire_endpoint:
	mov dword [rbp + 128], 64
	mov word [rbp + 132], 1
	mov word [rbp + 134], 0
	mov qword [rbp + 136], 0
	mov dword [rbp + 144], 1
	mov dword [rbp + 148], 32
	mov word [rbp + 152], 0
	mov word [rbp + 154], 0
	mov dword [rbp + 156], 32
	mov qword [rbp + 160], 0
	mov qword [rbp + 168], 0
	mov rax, CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_RECEIVE
	mov rcx, CAP_RIGHT_ENDPOINT_INSPECT | CAP_RIGHT_CLOSE
	or rax, rcx
	mov [rbp + 176], rax
	mov dword [rbp + 184], 0
	mov dword [rbp + 188], 0
	mov rax, SYSCALL_ENDPOINT_CREATE
	lea rdi, [rbp + 128]
	int 0x80
	ret

send_wire_publish:
	; RDI is the broker-local endpoint handle.
	mov dword [rbp + 384], 112
	mov word [rbp + 388], 1
	mov word [rbp + 390], 0
	mov qword [rbp + 392], 0
	mov qword [rbp + 400], 0
	mov qword [rbp + 408], 0
	mov qword [rbp + 416], 0
	mov qword [rbp + 424], 0
	mov dword [rbp + 432], 1
	mov dword [rbp + 436], 0
	mov dword [rbp + 440], 32
	mov word [rbp + 444], 0
	mov word [rbp + 446], 0
	mov dword [rbp + 448], 0
	mov dword [rbp + 452], 80
	mov qword [rbp + 456], 0
	; ZREG common header at inline offset 80.
	mov dword [rbp + 464], 0x5a524547
	mov word [rbp + 468], 1
	mov word [rbp + 470], 1
	mov dword [rbp + 472], 32
	mov dword [rbp + 476], 0
	mov rax, 0x445566778899aabb
	mov [rbp + 480], rax
	mov qword [rbp + 488], 0x9001
	mov rax, SYSCALL_ENDPOINT_SEND
	lea rsi, [rbp + 384]
	int 0x80
	ret

fail_1: mov edi, 1
	jmp exit
fail_2: mov edi, 2
	jmp exit
fail_3: mov edi, 3
	jmp exit
fail_4: mov edi, 4
	jmp exit
fail_5: mov edi, 5
	jmp exit
fail_6: mov edi, 6
	jmp exit
fail_7: mov edi, 7
	jmp exit
fail_8: mov edi, 8
	jmp exit
fail_9: mov edi, 9
	jmp exit
fail_10: mov edi, 10
	jmp exit
fail_11: mov edi, 11
	jmp exit
fail_12: mov edi, 12
	jmp exit
fail_13: mov edi, 13
	jmp exit
fail_14: mov edi, 14
	jmp exit
fail_15: mov edi, 15
	jmp exit
fail_16: mov edi, 16
	jmp exit
fail_17: mov edi, 17
	jmp exit
fail_18: mov edi, 18
	jmp exit
fail_19: mov edi, 19
	jmp exit
fail_20: mov edi, 20
	jmp exit
fail_21: mov edi, 21
	jmp exit
fail_22: mov edi, 22
	jmp exit
fail_23: mov edi, 23
	jmp exit
fail_24: mov edi, 24
	jmp exit
fail_25: mov edi, 25
	jmp exit
fail_26: mov edi, 26
	jmp exit
fail_27: mov edi, 27
	jmp exit
fail_28: mov edi, 28
	jmp exit
fail_29: mov edi, 29
	jmp exit
fail_30: mov edi, 30
	jmp exit
fail_31: mov edi, 31
	jmp exit
fail_32: mov edi, 32
exit:
	mov rax, SYSCALL_PROCESS_EXIT
	int 0x80
	hlt

child_code:
	cmp rdi, 1
	je child_provider
	cmp rdi, 2
	je child_client
	cmp rdi, 3
	je child_rollback
	mov edi, 90
	jmp child_exit
child_provider:
	and rsp, -16
	sub rsp, 128
	mov dword [rsp + 0], 96
	mov word [rsp + 4], 1
	mov word [rsp + 6], 1
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0
	mov dword [rsp + 32], 8
	mov word [rsp + 36], 0
	mov word [rsp + 38], 0
	mov dword [rsp + 40], 0
	mov dword [rsp + 44], 88
	mov qword [rsp + 48], 0
	mov qword [rsp + 56], 0
	mov qword [rsp + 64], 0
	mov qword [rsp + 72], 0
	mov qword [rsp + 80], 0
	mov rax, SYSCALL_ENDPOINT_RECEIVE
	mov rdi, rsi
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz child_bad
	cmp dword [rsp + 72], 4
	jne child_bad
	cmp dword [rsp + 88], 0x676e6970
	jne child_bad
	xor edi, edi
	jmp child_exit
child_client:
	and rsp, -16
	sub rsp, 320
	mov dword [rsp + 0], 88
	mov word [rsp + 4], 1
	mov word [rsp + 6], 1
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0
	mov qword [rsp + 32], 1
	mov qword [rsp + 40], 2
	mov dword [rsp + 48], 3
	mov dword [rsp + 52], 0
	mov dword [rsp + 56], 4
	mov word [rsp + 60], 0
	mov word [rsp + 62], 0
	mov dword [rsp + 64], 0
	mov dword [rsp + 68], 80
	mov qword [rsp + 72], 0
	mov dword [rsp + 80], 0x676e6970
	mov rax, SYSCALL_ENDPOINT_SEND
	mov rdi, [CONTROL + 32]
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz child_bad
	; Wait for a worker-created watch endpoint and receive ADDED.
.wait_watch:
	cmp qword [CONTROL + 176], 1
	je .receive_added
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_watch
.receive_added:
	call init_watch_receive
	mov rax, SYSCALL_ENDPOINT_RECEIVE
	mov rdi, [CONTROL + 184]
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz child_bad
	mov qword [CONTROL + 192], 1
	cmp word [rsp + 120], 1
	jne child_bad
.wait_overflow:
	cmp qword [CONTROL + 200], 1
	je .receive_overflow
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_overflow
.receive_overflow:
	call init_watch_receive
	mov rax, SYSCALL_ENDPOINT_RECEIVE
	mov rdi, [CONTROL + 184]
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz child_bad
	cmp word [rsp + 120], 3
	je .got_overflow
	mov qword [CONTROL + 280], 1
.wait_overflow_retry:
	cmp qword [CONTROL + 288], 1
	je .receive_overflow
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_overflow_retry
.got_overflow:
	mov qword [CONTROL + 208], 1
	; Map and inspect the two worker-installed immutable rescan slices.
.wait_rescan1:
	cmp qword [CONTROL + 232], 1
	je .map_rescan1
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_rescan1
.map_rescan1:
	; The installed slice is immutable: a writable map must be rejected.
	mov rax, SYSCALL_MEMORY_MAP
	mov rdi, [CONTROL + 216]
	mov rsi, 0x720000
	mov rdx, MEMORY_READ | MEMORY_WRITE
	int 0x80
	test rax, rax
	jns child_bad
	mov rax, SYSCALL_MEMORY_MAP
	mov rdi, [CONTROL + 216]
	mov rsi, 0x720000
	mov rdx, MEMORY_READ
	int 0x80
	test rax, rax
	jnz child_bad
	cmp qword [CONTROL + 224], 8
	jne child_bad
	; Eight 192-byte records are followed by eight 64-byte properties each.
	xor ecx, ecx
.check_property_offsets:
	mov eax, ecx
	imul eax, 192
	mov edx, ecx
	imul edx, 512
	add edx, 1536
	cmp dword [0x720000 + rax + 144], 8
	jne child_bad
	cmp dword [0x720000 + rax + 148], edx
	jne child_bad
	inc ecx
	cmp ecx, 8
	jne .check_property_offsets
	cmp byte [0x720000], 7
	jne child_bad
	cmp qword [0x720000 + 120], 1
	jb child_bad
	cmp byte [0x720000 + 5631], 0
	jne child_bad
	mov qword [CONTROL + 240], 1
.wait_rescan2:
	cmp qword [CONTROL + 264], 1
	je .map_rescan2
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_rescan2
.map_rescan2:
	mov rax, SYSCALL_MEMORY_MAP
	mov rdi, [CONTROL + 248]
	mov rsi, 0x740000
	mov rdx, MEMORY_READ
	int 0x80
	test rax, rax
	jnz child_bad
	cmp qword [CONTROL + 256], 6
	jne child_bad
	cmp byte [0x740000], 7
	jne child_bad
	mov qword [CONTROL + 272], 1
	xor edi, edi
	jmp child_exit
init_watch_receive:
	pop r11
	mov dword [rsp + 0], 264
	mov word [rsp + 4], 1
	mov word [rsp + 6], 1
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0
	mov dword [rsp + 32], 176
	mov word [rsp + 36], 0
	mov word [rsp + 38], 0
	mov dword [rsp + 40], 0
	mov dword [rsp + 44], 88
	mov qword [rsp + 48], 0
	mov qword [rsp + 56], 0
	mov qword [rsp + 64], 0
	mov qword [rsp + 72], 0
	mov qword [rsp + 80], 0
	push r11
	ret
child_rollback:
	mov qword [CONTROL + 120], 1
	xor edi, edi
	jmp child_exit
child_bad:
	mov edi, 91
child_exit:
	mov rax, SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
child_code_end:
