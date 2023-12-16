// clang-format off

#define staticfn(x) x:endbr64;
#define fn(x) .global x;x:endbr64;

.section ".note.GNU-stack"

.text