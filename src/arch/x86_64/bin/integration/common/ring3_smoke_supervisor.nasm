bits 64

section .text.production_init_start
global _start
global ring3_smoke_supervisor_artifact_v1
extern ring3_smoke_supervisor_main

_start:
	call ring3_smoke_supervisor_main
	ud2

ring3_smoke_supervisor_artifact_v1:
	db "ZERO_INTEGRATION_RING3_SMOKE_SUPERVISOR_V1", 0

section .note.GNU-stack noalloc noexec nowrite progbits
