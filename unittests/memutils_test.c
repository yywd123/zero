#include <stdio.h>
#include <stdint.h>
#include <utils/memutils.h>

long strlen(const char *str) {
	const char *s;
	for (s = str; *s; ++s);
	return (s - str);
}

// 测试 memmove
void test_memmove() {
	char src[] = "Hello World";
	char dest[20];

	// 基本测试
	memmove(dest, src, strlen(src) + 1);
	printf("memmove test 1: %s\n", dest);

	// 重叠测试 - dest 在 src 之后
	memmove(src + 6, src, 5);
	printf("memmove test 2: %s\n", src);

	// 重叠测试 - dest 在 src 之前
	memmove(src, src + 6, 5);
	printf("memmove test 3: %s\n", src);
}

// 测试 memcpy
void test_memcpy() {
	char src[] = "Hello World";
	char dest[20];

	// 基本测试
	memcpy(dest, src, strlen(src) + 1);
	printf("memcpy test 1: %s\n", dest);
}

// 测试 memcmp
void test_memcmp() {
	char s1[] = "Hello";
	char s2[] = "Hello";
	char s3[] = "Hellp";

	// 相等测试
	int result = memcmp(s1, s2, 5);
	printf("memcmp test 1: %d\n", result);

	// 不等测试
	result = memcmp(s1, s3, 5);
	printf("memcmp test 2: %d\n", result);

	// 部分相等测试
	result = memcmp(s1, s3, 4);
	printf("memcmp test 3: %d\n", result);
}

// 测试 memset
void test_memset() {
	char buffer[20];

	// 基本测试
	memset(buffer, 'A', 10);
	buffer[10] = '\0';
	printf("memset test 1: %s\n", buffer);

	// 零测试
	memset(buffer, 0, 10);
	printf("memset test 2: %s\n", buffer);
}

// 测试 memuniq
void test_memuniq() {
	uint8_t buffer[] = {2, 2, 2, 3, 3, 3, 4, 4, 4, 4};

	// 基本测试
	size_t count = memuniq(buffer, 10, 2);
	printf("memuniq test 1.1: %zu\n", count);
  
  count = memuniq(buffer + 3, 7, 3);
	printf("memuniq test 1.2: %zu\n", count);

	// 不存在测试
	count = memuniq(buffer, 10, 5);
	printf("memuniq test 2: %zu\n", count);

	// 边界测试
	count = memuniq(buffer, 0, 2);
	printf("memuniq test 3: %zu\n", count);
}

int memutils_test(int argc, char **argv) {
  printf("memutils_test: start\n");
	test_memmove();
	test_memcpy();
	test_memcmp();
	test_memset();
	test_memuniq();
  printf("memutils_test: end\n");
	return 0;
}
