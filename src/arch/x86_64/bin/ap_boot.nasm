AP_STARTUP_ADDR equ 0x6000
AP_PARAM_CR3 equ 0x7600
AP_PARAM_STACK equ 0x7608
AP_PARAM_JUMPADDR equ 0x7610

AP_STACK_SIZE equ 1 << (12 + 4)

org AP_STARTUP_ADDR

bits 16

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

  mov dword eax, [AP_PARAM_CR3]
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

  mov qword rbp, [AP_PARAM_STACK]
  mov rsp, rbp
  add rsp, AP_STACK_SIZE

  call [AP_PARAM_JUMPADDR]

  hlt
