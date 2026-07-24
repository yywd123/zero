#pragma once

#include <stdbool.h>
#include <stdio.h>

#define TEST_CHECK(condition)                                                  \
	do {                                                                         \
		if(!(condition)) {                                                          \
			fprintf(stderr, "    %s:%d: 检查失败: %s\n", __FILE__, __LINE__,          \
				#condition);                                                             \
			return false;                                                              \
		}                                                                          \
	} while(0)

#define TEST_ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
