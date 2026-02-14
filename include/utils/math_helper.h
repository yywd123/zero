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

#define math_max(a, b)                                                         \
	({                                                                           \
		typeof(a) __a = (a);                                                       \
		typeof(b) __b = (b);                                                       \
		__a > __b ? __a : __b;                                                     \
	})

#define math_min(a, b)                                                         \
	({                                                                           \
		typeof(a) __a = (a);                                                       \
		typeof(b) __b = (b);                                                       \
		__a < __b ? __a : __b;                                                     \
	})
