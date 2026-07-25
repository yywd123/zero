.global arch_copy_from_user_unchecked
.global copy_from_user_fault_begin
.global copy_from_user_fault_end
.global copy_from_user_fault_recovery
.global arch_copy_to_user_unchecked
.global copy_to_user_fault_begin
.global copy_to_user_fault_end
.global copy_to_user_fault_recovery

arch_copy_from_user_unchecked:
	test %rdx, %rdx
	jz 2f
	mov %rdx, %rcx
copy_from_user_fault_begin:
	rep movsb
copy_from_user_fault_end:
2:
	xor %eax, %eax
	ret

copy_from_user_fault_recovery:
	mov $-14, %rax		# 14是#PF的中断号
	ret

arch_copy_to_user_unchecked:
	test %rdx, %rdx
	jz 4f
	mov %rdx, %rcx
copy_to_user_fault_begin:
	rep movsb
copy_to_user_fault_end:
4:
	xor %eax, %eax
	ret

copy_to_user_fault_recovery:
	mov $-14, %rax		# 14是#PF的中断号
	ret

.section ".note.GNU-stack"
