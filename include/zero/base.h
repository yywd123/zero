#pragma once

#ifndef __ASSEMBLER__
#include <stdint.h>

#define ZERO_BIT64(n) (UINT64_C(1) << (n))
#else
#define ZERO_BIT64(n) (1 << (n))
#endif
