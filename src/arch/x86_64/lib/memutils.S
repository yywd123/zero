.globl memmove, memcpy, memcmp, memset, memdiff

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
  mov %rdi, %r8
  mov %sil, %al
  mov %rdx, %rcx
  cld
  rep stosb
  mov %r8, %rax
  ret

// size_t memdiff(void *buf, size_t bufsize, uint8_t byte)
memdiff:
  cmp $0, %rsi
  je __memdiff_eq

  mov %rsi, %r8
  mov %rsi, %rcx
  mov %rdx, %rax
  cld
  repe scasb
  je __memdiff_eq

  sub %rcx, %r8
  lea -1(%r8), %rax
  ret
__memdiff_eq:
  mov %rsi, %rax
  ret

.section ".note.GNU-stack"
