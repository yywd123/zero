.org 0x8000

.code16
.global __apBootstrap_start, __apBootstrap_end
__apBootstrap_start:

movb $1, 0x7c00   //  向bsp报告ap已经启动(不然就当开启失败)
hlt

__apBootstrap_end:

.section ".note.GNU-stack"