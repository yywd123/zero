org 0x8000

bits 16

; hlt
cli
cld

jmp start

gdt:
  dq 0x0000000000000000
  dq 0x00209a0000000000

gdtr:
  dw $ - gdt - 1
  dd gdt

start:
  mov eax, 10100000b
  mov cr4, eax

  mov dword eax, [0x7c00]
  mov cr3, eax

  mov ecx, 0xc0000080
  rdmsr
  or eax, 0x00000100
  wrmsr

  mov ebx, cr0
  or ebx, 0x80000001
  mov cr0, ebx

  lgdt [gdtr]

  jmp 8:long_mode

bits 64
long_mode:
  mov ax, 0
  mov ds, ax
  mov es, ax
  mov fs, ax
  mov gs, ax
  mov ss, ax

  mov qword rbp, [0x7c08]
  mov rsp, rbp
  add rsp, 0x4000

  call [0x7c10]

  hlt
