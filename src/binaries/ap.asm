org 0x8000

bits 16

cli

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

jmp 1 << 3:_

gdt:
  dq 0x0000000000000000
  dq 0x00209A0000000000

gdtr:
  dw $ - gdt - 1
  dd gdt

bits 64
_:
  mov ax, 0
  mov ds, ax
  mov es, ax
  mov fs, ax
  mov gs, ax
  mov ss, ax

  mov qword rsp, [0x7c10]
  mov rbp, rsp

  call [0x7c08]

  hlt
