.globl spinlock_acquire, spinlock_release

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

//  void spinlock_release(lock_t *lock);
spinlock_release:
  movl $0, (%rdi)

  xorq %rax, %rax
  movl 4(%rdi), %eax
  pushq %rax
  popfq

  ret

.section ".note.GNU-stack"
