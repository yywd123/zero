#define IMPORT_BIN(name, path) \
.global __##name, __end_##name;	\
__##name:;	\
.incbin path;	\
__end_##name:;

.text

IMPORT_BIN(ap, "src/binaries/ap.bin")

.section ".note.GNU-stack"
