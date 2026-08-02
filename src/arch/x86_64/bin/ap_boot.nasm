AP_STARTUP_ADDR equ 0x6000
AP_PARAM_CR3 equ 0x7600
AP_PARAM_STACK equ 0x7608
AP_PARAM_JUMPADDR equ 0x7610

CR0_MP equ (1 << 1)
CR0_EM equ (1 << 2)
CR0_TS equ (1 << 3)
CR0_NE equ (1 << 5)
CR0_WP equ (1 << 16)
CR0_PE equ (1 << 0)
CR0_PG equ (1 << 31)
CR4_PAE equ (1 << 5)
CR4_PGE equ (1 << 7)
CR4_OSFXSR equ (1 << 9)
CR4_OSXMMEXCPT equ (1 << 10)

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
  mov eax, CR4_PAE | CR4_PGE | CR4_OSFXSR | CR4_OSXMMEXCPT
  mov cr4, eax

  mov dword eax, [AP_PARAM_CR3]
  mov cr3, eax

  mov ecx, 0xc0000080
  rdmsr
  or eax, 0x00000900
  wrmsr

  mov ebx, cr0
  and ebx, ~(CR0_EM | CR0_TS)
  or ebx, CR0_MP | CR0_NE | CR0_WP | CR0_PE | CR0_PG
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

  mov qword rsp, [AP_PARAM_STACK]
  mov rbp, rsp

  fninit
  ldmxcsr [mxcsr_initial]
  lidt [early_idtr]

  call [AP_PARAM_JUMPADDR]

  hlt

early_exception:
  cli
  cld
.halt:
  hlt
  jmp .halt

align 16
mxcsr_initial:
  dd 0x1f80

%macro EARLY_IDT_GATE 0
  dw early_exception
  dw 8
  db 0
  db 0x8e
  dw 0
  dd 0
  dd 0
%endmacro

align 16
early_idt:
%rep 32
  EARLY_IDT_GATE
%endrep
early_idt_end:

early_idtr:
  dw early_idt_end - early_idt - 1
  dq early_idt
