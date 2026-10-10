.globl raw_spinlock_acquire, raw_spinlock_try_acquire, raw_spinlock_release
.globl irq_spinlock_acquire, irq_spinlock_try_acquire, irq_spinlock_release

// 裸自旋锁不更改rflags中的中断标志 调用者应自行管理中断上下文的状态
raw_spinlock_acquire:
  lock btsl $0, (%rdi)
  jc _raw_spin
  ret

_raw_spin:
  pause
  testl $1, (%rdi)
  jnz _raw_spin
  jmp raw_spinlock_acquire

raw_spinlock_try_acquire:
  lock btsl $0, (%rdi)
  setnc %al
  movzbl %al, %eax
  ret

raw_spinlock_release:
  movl $0, (%rdi)
  ret

// irq_flags_t irq_spinlock_acquire(irq_spinlock_t *lock);
irq_spinlock_acquire:
  pushfq
#ifndef ZERO_HOST_TEST
  cli
#endif

  popq %rax

_acquire:
  lock btsl $0, (%rdi)
  jc _spin

  ret

_spin:
  pause
  testl $1, (%rdi)
  jnz _spin
  jmp _acquire

// int irq_spinlock_try_acquire(irq_spinlock_t *lock, irq_flags_t *flags);
irq_spinlock_try_acquire:
  pushfq
#ifndef ZERO_HOST_TEST
  cli
#endif

  popq %rdx

  lock btsl $0, (%rdi)
  jc _try_fail


  movq %rdx, (%rsi)
  movl $1, %eax
  ret

_try_fail:
  pushq %rdx
  popfq
  xorl %eax, %eax
  ret

// void irq_spinlock_release(irq_spinlock_t *lock, irq_flags_t flags);
irq_spinlock_release:
  movl $0, (%rdi)

#ifndef ZERO_HOST_TEST
  pushq %rsi
  popfq
#endif

  ret

.section ".note.GNU-stack"
