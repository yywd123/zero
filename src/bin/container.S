#define IMPORT_BIN(name, path) \
.global __##name, __end_##name;	\
__##name:;	\
.incbin path;	\
__end_##name:;

.data

IMPORT_BIN(ap_boot, "src/bin/ap_boot.bin")

.section ".note.GNU-stack"
