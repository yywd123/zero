.globl memmove, memcpy, memcmp, memset, memuniq

// void *memmove(void *dest, const void *src, size_t n)
memmove:
  mov %rdi, %rax
  mov %rdx, %rcx
  cmp %rsi, %rdi
  jl __memcpy

  std
  lea -1(%rdi, %rdx, 1), %rdi
  lea -1(%rsi, %rdx, 1), %rsi
  rep movsb
  cld
  ret

// void *memcpy(void *dest, const void *src, size_t n)
memcpy:
  mov %rdi, %rax
  mov %rdx, %rcx
__memcpy:
  cld
  rep movsb
  ret

// int memcmp(const void *s1, const void *s2, size_t n)
memcmp:
  mov %rdx, %rcx
  cld
  repe cmpsb
  je __memcpy_eq

  movzbl -1(%rsi), %ecx
  movzbl -1(%rdi), %eax
  sub %ecx, %eax
  ret
__memcpy_eq:
  xor %eax, %eax
  ret

// void *memset(void *s, int c, size_t n)
memset:
  mov %rdi, %rax
  mov %sil, %al
  mov %rdx, %rcx
  cld
  rep stosb
  ret

// size_t memuniq(void *buf, size_t bufsize, uint8_t byte)
memuniq:
  cmp $0, %rsi
  je __memuniq_eq

  mov %rsi, %r8
  mov %rsi, %rcx
  mov %rdx, %rax
  cld
  repe scasb
  je __memuniq_eq

  sub %rcx, %r8
  lea -1(%r8), %rax
  ret
__memuniq_eq:
  mov %rsi, %rax
  ret

.section ".note.GNU-stack"
