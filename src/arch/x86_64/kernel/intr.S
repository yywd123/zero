/*
 * x86_64 interrupt/exception 汇编入口。
 *
 * CPU 已自动压入 RIP/CS/RFLAGS；跨 privilege level 时还会压入 RSP/SS。
 * 部分 exception 还会自动压入 error code。下面两组宏为无 error code 的
 * vector 补一个 0，使所有入口都能交给 _intr_handler 构造统一 intr_regs_frame。
 * _intr_handler 保存通用寄存器和 FXSAVE 状态、执行 cld 后调用 C 层 intr_handler；
 * 返回时按 C 层选出的 frame 恢复状态并通过 iretq 回到 ring 3 或被中断的 ring 0。
 *
 * cld 是必需的：ring 3 可以设置 Direction Flag，内核字符串操作必须始终按正向执行。
 * C 层分发见 src/arch/x86_64/kernel/intr.c，frame 布局见 include/kernel/intr.h。
 * 详见 doc/learning/interrupt-and-syscall.md
 */
#include <kernel/cpu.h>
#include <kernel/io.h>

.macro INTENTRY_NOERR n
.global intr_entry_\n
intr_entry_\n:
	pushq $0
	pushq $0x\n
	pushq %rax
	leaq _intr_handler(%rip), %rax
	jmp *%rax
.endm

.macro INTENTRY_WITHERR n
.global intr_entry_\n
intr_entry_\n:
	pushq $0x\n
	pushq %rax
	leaq _intr_handler(%rip), %rax
	jmp *%rax
.endm

INTENTRY_NOERR 00 	//	#DE	除以0
INTENTRY_NOERR 01 	//	#DB	调试
INTENTRY_NOERR 03 	//	#BP	断点
INTENTRY_NOERR 04 	//	#OF 溢出
INTENTRY_NOERR 05 	//	#BR BOUND range exceeded
INTENTRY_NOERR 06 	//	#UD	未定义指令
INTENTRY_NOERR 07 	//	#NM	设备未就绪
INTENTRY_WITHERR 0a 	//	#TS	无效的TSS
INTENTRY_WITHERR 0b 	//	#NP	段不存在
INTENTRY_WITHERR 0c 	//	#SS 堆栈段故障
INTENTRY_WITHERR 0d 	//	#GP 一般保护故障
INTENTRY_WITHERR 0e 	//	#PF	缺页
INTENTRY_NOERR 10 	//	#MF	x87浮点数异常
INTENTRY_WITHERR 11 	//	#AC 内存数据引用未对齐 仅在Ring3触发
INTENTRY_NOERR 13 	//	#XM	SIMD浮点数异常

/* Save before RDMSR or argument setup so the crash slot receives raw GPRs. */
.macro FATAL_SAVE_GPRS
	pushq %r15
	pushq %r14
	pushq %r13
	pushq %r12
	pushq %r11
	pushq %r10
	pushq %r9
	pushq %r8
	pushq %rbp
	pushq %rdi
	pushq %rsi
	pushq %rdx
	pushq %rcx
	pushq %rbx
	pushq %rax
.endm

.macro FATAL_RESTORE_GPRS
	popq %rax
	popq %rbx
	popq %rcx
	popq %rdx
	popq %rsi
	popq %rdi
	popq %rbp
	popq %r8
	popq %r9
	popq %r10
	popq %r11
	popq %r12
	popq %r13
	popq %r14
	popq %r15
.endm

/*
 * User GS is fixed at zero, so a ring-0 frame with GS_BASE zero identifies the
 * return-side swapgs window. R13 records whether a resumable NMI must swap back.
 */
.macro FATAL_NORMALIZE_GS cs_offset
	xor %r13d, %r13d
	testq $SELECTOR_PRIVILEGE_MASK, \cs_offset(%rsp)
	jnz 1f
	mov $MSR_GS_BASE, %ecx
	rdmsr
	test %eax, %eax
	jnz 2f
	test %edx, %edx
	jnz 2f
1:
	swapgs
	mov $1, %r13d
2:
.endm

.macro FATAL_IST_ENTRY name vector has_error hardware_offset cs_offset
.global \name
\name:
	FATAL_SAVE_GPRS
	FATAL_NORMALIZE_GS \cs_offset
	xor %eax, %eax
	mov $1, %edx
	lock cmpxchgl %edx, %gs:CPU_FATAL_IST_ACTIVE_OFFSET
	jnz .Lfatal_nested_\@
	mov %rsp, %r12
	mov %rsp, %rcx
	lea \hardware_offset(%rsp), %rdx
.if \has_error
	mov 120(%rsp), %rsi
.else
	xor %esi, %esi
.endif
	mov $\vector, %edi
	cld
	andq $-16, %rsp
	call arch_fatal_ist_entry
	mov %r12, %rsp
	movl $0, %gs:CPU_FATAL_IST_ACTIVE_OFFSET
	test %r13d, %r13d
	jz .Lfatal_restore_\@
	swapgs
.Lfatal_restore_\@:
	FATAL_RESTORE_GPRS
	iretq
.Lfatal_nested_\@:
	cli
.Lfatal_nested_halt_\@:
	hlt
	jmp .Lfatal_nested_halt_\@
.endm

FATAL_IST_ENTRY intr_entry_02 INTERRUPT_VECTOR_NMI 0 120 128
FATAL_IST_ENTRY intr_entry_08 INTERRUPT_VECTOR_DOUBLE_FAULT 1 128 136
FATAL_IST_ENTRY intr_entry_12 INTERRUPT_VECTOR_MACHINE_CHECK 0 120 128

INTENTRY_NOERR 14
INTENTRY_WITHERR 15 	// #CP Control-protection exception
INTENTRY_NOERR 16
INTENTRY_NOERR 17
INTENTRY_NOERR 18
INTENTRY_NOERR 19
INTENTRY_NOERR 1a
INTENTRY_NOERR 1b
INTENTRY_NOERR 1c
INTENTRY_WITHERR 1d 	// #VC VMM communication exception (AMD)
INTENTRY_WITHERR 1e 	// #SX Security exception (AMD)
INTENTRY_NOERR 1f

INTENTRY_NOERR 20
INTENTRY_NOERR 21
INTENTRY_NOERR 22
INTENTRY_NOERR 23
INTENTRY_NOERR 24
INTENTRY_NOERR 25
INTENTRY_NOERR 26
INTENTRY_NOERR 27
INTENTRY_NOERR 28
INTENTRY_NOERR 29
INTENTRY_NOERR 2a
INTENTRY_NOERR 2b
INTENTRY_NOERR 2c
INTENTRY_NOERR 2d
INTENTRY_NOERR 2e
INTENTRY_NOERR 2f
INTENTRY_NOERR 30
INTENTRY_NOERR 31
INTENTRY_NOERR 32
INTENTRY_NOERR 33
INTENTRY_NOERR 34
INTENTRY_NOERR 35
INTENTRY_NOERR 36
INTENTRY_NOERR 37
INTENTRY_NOERR 38
INTENTRY_NOERR 39
INTENTRY_NOERR 3a
INTENTRY_NOERR 3b
INTENTRY_NOERR 3c
INTENTRY_NOERR 3d
INTENTRY_NOERR 3e
INTENTRY_NOERR 3f
INTENTRY_NOERR 40
INTENTRY_NOERR 41
INTENTRY_NOERR 42
INTENTRY_NOERR 43
INTENTRY_NOERR 44
INTENTRY_NOERR 45
INTENTRY_NOERR 46
INTENTRY_NOERR 47
INTENTRY_NOERR 48
INTENTRY_NOERR 49
INTENTRY_NOERR 4a
INTENTRY_NOERR 4b
INTENTRY_NOERR 4c
INTENTRY_NOERR 4d
INTENTRY_NOERR 4e
INTENTRY_NOERR 4f
INTENTRY_NOERR 50
INTENTRY_NOERR 51
INTENTRY_NOERR 52
INTENTRY_NOERR 53
INTENTRY_NOERR 54
INTENTRY_NOERR 55
INTENTRY_NOERR 56
INTENTRY_NOERR 57
INTENTRY_NOERR 58
INTENTRY_NOERR 59
INTENTRY_NOERR 5a
INTENTRY_NOERR 5b
INTENTRY_NOERR 5c
INTENTRY_NOERR 5d
INTENTRY_NOERR 5e
INTENTRY_NOERR 5f
INTENTRY_NOERR 60
INTENTRY_NOERR 61
INTENTRY_NOERR 62
INTENTRY_NOERR 63
INTENTRY_NOERR 64
INTENTRY_NOERR 65
INTENTRY_NOERR 66
INTENTRY_NOERR 67
INTENTRY_NOERR 68
INTENTRY_NOERR 69
INTENTRY_NOERR 6a
INTENTRY_NOERR 6b
INTENTRY_NOERR 6c
INTENTRY_NOERR 6d
INTENTRY_NOERR 6e
INTENTRY_NOERR 6f
INTENTRY_NOERR 70
INTENTRY_NOERR 71
INTENTRY_NOERR 72
INTENTRY_NOERR 73
INTENTRY_NOERR 74
INTENTRY_NOERR 75
INTENTRY_NOERR 76
INTENTRY_NOERR 77
INTENTRY_NOERR 78
INTENTRY_NOERR 79
INTENTRY_NOERR 7a
INTENTRY_NOERR 7b
INTENTRY_NOERR 7c
INTENTRY_NOERR 7d
INTENTRY_NOERR 7e
INTENTRY_NOERR 7f
INTENTRY_NOERR 80
INTENTRY_NOERR 81
INTENTRY_NOERR 82
INTENTRY_NOERR 83
INTENTRY_NOERR 84
INTENTRY_NOERR 85
INTENTRY_NOERR 86
INTENTRY_NOERR 87
INTENTRY_NOERR 88
INTENTRY_NOERR 89
INTENTRY_NOERR 8a
INTENTRY_NOERR 8b
INTENTRY_NOERR 8c
INTENTRY_NOERR 8d
INTENTRY_NOERR 8e
INTENTRY_NOERR 8f
INTENTRY_NOERR 90
INTENTRY_NOERR 91
INTENTRY_NOERR 92
INTENTRY_NOERR 93
INTENTRY_NOERR 94
INTENTRY_NOERR 95
INTENTRY_NOERR 96
INTENTRY_NOERR 97
INTENTRY_NOERR 98
INTENTRY_NOERR 99
INTENTRY_NOERR 9a
INTENTRY_NOERR 9b
INTENTRY_NOERR 9c
INTENTRY_NOERR 9d
INTENTRY_NOERR 9e
INTENTRY_NOERR 9f
INTENTRY_NOERR a0
INTENTRY_NOERR a1
INTENTRY_NOERR a2
INTENTRY_NOERR a3
INTENTRY_NOERR a4
INTENTRY_NOERR a5
INTENTRY_NOERR a6
INTENTRY_NOERR a7
INTENTRY_NOERR a8
INTENTRY_NOERR a9
INTENTRY_NOERR aa
INTENTRY_NOERR ab
INTENTRY_NOERR ac
INTENTRY_NOERR ad
INTENTRY_NOERR ae
INTENTRY_NOERR af
INTENTRY_NOERR b0
INTENTRY_NOERR b1
INTENTRY_NOERR b2
INTENTRY_NOERR b3
INTENTRY_NOERR b4
INTENTRY_NOERR b5
INTENTRY_NOERR b6
INTENTRY_NOERR b7
INTENTRY_NOERR b8
INTENTRY_NOERR b9
INTENTRY_NOERR ba
INTENTRY_NOERR bb
INTENTRY_NOERR bc
INTENTRY_NOERR bd
INTENTRY_NOERR be
INTENTRY_NOERR bf
INTENTRY_NOERR c0
INTENTRY_NOERR c1
INTENTRY_NOERR c2
INTENTRY_NOERR c3
INTENTRY_NOERR c4
INTENTRY_NOERR c5
INTENTRY_NOERR c6
INTENTRY_NOERR c7
INTENTRY_NOERR c8
INTENTRY_NOERR c9
INTENTRY_NOERR ca
INTENTRY_NOERR cb
INTENTRY_NOERR cc
INTENTRY_NOERR cd
INTENTRY_NOERR ce
INTENTRY_NOERR cf
INTENTRY_NOERR d0
INTENTRY_NOERR d1
INTENTRY_NOERR d2
INTENTRY_NOERR d3
INTENTRY_NOERR d4
INTENTRY_NOERR d5
INTENTRY_NOERR d6
INTENTRY_NOERR d7
INTENTRY_NOERR d8
INTENTRY_NOERR d9
INTENTRY_NOERR da
INTENTRY_NOERR db
INTENTRY_NOERR dc
INTENTRY_NOERR dd
INTENTRY_NOERR de
INTENTRY_NOERR df
INTENTRY_NOERR e0
INTENTRY_NOERR e1
INTENTRY_NOERR e2
INTENTRY_NOERR e3
INTENTRY_NOERR e4
INTENTRY_NOERR e5
INTENTRY_NOERR e6
INTENTRY_NOERR e7
INTENTRY_NOERR e8
INTENTRY_NOERR e9
INTENTRY_NOERR ea
INTENTRY_NOERR eb
INTENTRY_NOERR ec
INTENTRY_NOERR ed
INTENTRY_NOERR ee
INTENTRY_NOERR ef
INTENTRY_NOERR f0
INTENTRY_NOERR f1
INTENTRY_NOERR f2
INTENTRY_NOERR f3
INTENTRY_NOERR f4
INTENTRY_NOERR f5
INTENTRY_NOERR f6
INTENTRY_NOERR f7
INTENTRY_NOERR f8
INTENTRY_NOERR f9
INTENTRY_NOERR fa
INTENTRY_NOERR fb
INTENTRY_NOERR fc
INTENTRY_NOERR fd
INTENTRY_NOERR fe
INTENTRY_NOERR ff

.extern intr_handler
_intr_handler:
	cli
	pop %rax                # 恢复宏中保存的rax原始值

	# 如果从用户态切换来的 就swapgs 让内核能用上per_cpu
	testq $SELECTOR_PRIVILEGE_MASK, HARDWARE_FRAME_CS_OFFSET(%rsp)
	jz no_switch_gs
	swapgs
no_switch_gs:
	cld

	# 1. 压入所有通用寄存器 顺序与struct regs_block一致
	push %r15
	push %r14
	push %r13
	push %r12
	push %r11
	push %r10
	push %r9
	push %r8
	push %rbp
	push %rdi
	push %rsi
	push %rdx
	push %rcx
	push %rbx
	push %rax

	# Kernel C code never observes a user TLS base.
	xor %eax, %eax
	xor %edx, %edx
	mov $MSR_FS_BASE, %ecx
	wrmsr
	movq $0, %gs:CPU_USER_FS_BASE_OFFSET

	# 2. 分配cr3和fx_state的空间（16 字节）
	sub $16, %rsp

	# 此时rsp为intr_handler的参数frame
	mov %rsp, %rdi

	# 3. 计算16字节对齐的fxsave缓冲区地址
	#    这个缓冲区位于结构体下方 我们基于当前rsp向下分配512+15字节 再向下取整得到16字节对齐
	mov %rsp, %rcx
	sub $(FXSAVE_AREA_SIZE + FXSAVE_AREA_ALIGNMENT - 1), %rcx
	andq $~(FXSAVE_AREA_ALIGNMENT - 1), %rcx

	# 4. 保存cr3和fx_state到结构体中
	mov %cr3, %rax
	mov %rax, (%rsp)            # cr3
	mov %rcx, 8(%rsp)           # fx_state

	# 5. 将浮点状态保存到对齐的缓冲区
	fxsave64 (%rcx)

	# 6. 调整rsp到缓冲区下方 为c函数预留128字节栈空间
	mov %rcx, %rsp
	sub $INTERRUPT_CALL_SCRATCH_SIZE, %rsp

	leaq intr_handler(%rip), %rax
	call *%rax

_intr_handler_restore_regs:
	# 7. 开始恢复寄存器
	# rax存储着intr_handler的返回值 是中断帧的起始地址 即&frame->cr3
	mov %rax, %rsp

	# 8. 恢复cr3和fx_state
	pop %rcx
	test %rcx, %rcx
	jz skip_load_cr3
	cmpl $CPU_SCHED_COMMIT, %gs:CPU_SCHED_TRANSITION_STAGE_OFFSET
	jne restore_cr3_without_switch_commit

	incq %gs:CPU_SWITCH_GENERATION_OFFSET
	movl $CPU_AS_SWITCHING, %gs:CPU_ADDRESS_SPACE_STATE_OFFSET
	mov %rcx, %cr3
	mov %rcx, %gs:CPU_ACTIVE_PGD_OFFSET
	mov %gs:CPU_SCHED_NEXT_THREAD_OFFSET, %rdx
	mov %rdx, %gs:CPU_CURRENT_THREAD_OFFSET
	mov %gs:CPU_SCHED_NEXT_ADDRESS_SPACE_OFFSET, %rdx
	mov %rdx, %gs:CPU_ACTIVE_ADDRESS_SPACE_OFFSET
	movq $0, %gs:CPU_SCHED_NEXT_THREAD_OFFSET
	movq $0, %gs:CPU_SCHED_NEXT_ADDRESS_SPACE_OFFSET
	test %rdx, %rdx
	jz commit_kernel_address_space
	movl $CPU_AS_USER, %gs:CPU_ADDRESS_SPACE_STATE_OFFSET
	jmp skip_load_cr3
commit_kernel_address_space:
	movl $CPU_AS_KERNEL, %gs:CPU_ADDRESS_SPACE_STATE_OFFSET
	jmp skip_load_cr3
restore_cr3_without_switch_commit:
	mov %rcx, %cr3
skip_load_cr3:
	cmpl $CPU_SCHED_COMMIT, %gs:CPU_SCHED_TRANSITION_STAGE_OFFSET
	jne skip_switch_commit_publish
	incq %gs:CPU_SWITCH_GENERATION_OFFSET
	movl $CPU_SCHED_OUTSIDE, %gs:CPU_SCHED_TRANSITION_STAGE_OFFSET
skip_switch_commit_publish:

	pop %rcx
	fxrstor64 (%rcx)

	# 最终 user-return validation 持有 reader，CPU residency 发布后才能释放。
	mov %gs:CPU_USER_RETURN_ADDRESS_SPACE_OFFSET, %rax
	test %rax, %rax
	jz no_user_return_reader
	lock decl ADDRESS_SPACE_USER_RETURN_GATE_OFFSET(%rax)
	movq $0, %gs:CPU_USER_RETURN_ADDRESS_SPACE_OFFSET
no_user_return_reader:
	mov %gs:CPU_USER_FS_BASE_OFFSET, %rax
	mov %rax, %rdx
	shr $32, %rdx
	mov $MSR_FS_BASE, %ecx
	wrmsr

	# 9. 恢复通用寄存器
	pop %rax
	pop %rbx
	pop %rcx
	pop %rdx
	pop %rsi
	pop %rdi
	pop %rbp
	pop %r8
	pop %r9
	pop %r10
	pop %r11
	pop %r12
	pop %r13
	pop %r14
	pop %r15

	# 10. 恢复gs
	testq $SELECTOR_PRIVILEGE_MASK, HARDWARE_FRAME_CS_OFFSET(%rsp)
	jz no_restore_gs
	swapgs
no_restore_gs:
	add $INTERRUPT_FRAME_PREFIX_SIZE, %rsp
	iretq

.section ".note.GNU-stack"
