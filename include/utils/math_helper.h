#pragma once

#define math_rounddown(x, align)                                               \
	({                                                                           \
		typeof(x) _x = (x);                                                        \
		typeof(align) _align = (align);                                            \
		_x - (_x % _align);                                                        \
	})

#define math_roundup(x, align)                                                 \
	({                                                                           \
		typeof(x) _x = (x);                                                        \
		typeof(align) _align = (align);                                            \
		((_x + _align - 1) & ~(_align - 1));                                       \
	})

#define math_rounddown_const(x, align) ((x) - ((x) % (align)))
#define math_roundup_const(x, align)                                           \
	(math_rounddown_const((x) + (align) - 1, (align)))
