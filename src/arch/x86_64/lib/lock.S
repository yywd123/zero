.globl spinlock_acquire, spinlock_try_acquire, spinlock_release

/* 
  typedef volatile struct {
    uint32_t lock;
    uint32_t rflags;
  } spinlock_t;
*/

//  void spinlock_acquire(lock_t *lock);
spinlock_acquire:
  pushfq
  cli

  popq %rax
  
  _acquire:
  lock btsl $0, (%rdi)
  jc _spin
  
  movl %eax, 4(%rdi)
  ret
  
  _spin:
  pause
  testl $1, (%rdi)
  jnz _spin
  jmp _acquire

//  int spinlock_try_acquire(lock_t *lock);
//  成功返回 1，失败返回 0
spinlock_try_acquire:
  pushfq
  cli
  popq %rax

  lock btsl $0, (%rdi)
  jc _try_fail

  movl %eax, 4(%rdi)
  movl $1, %eax
  ret

  _try_fail:
  pushq %rax
  popfq
  xorl %eax, %eax
  ret

//  void spinlock_release(lock_t *lock);
spinlock_release:
  movl $0, (%rdi)

  xorq %rax, %rax
  movl 4(%rdi), %eax
  pushq %rax
  popfq

  ret

.section ".note.GNU-stack"
