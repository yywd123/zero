#pragma once


void *memmove(void *dest, const void *src, size_t n);
void *memcpy(void *dest, const void *src, size_t n);
int memcmp(const void *s1, const void *s2, size_t n);
void *memset(void *s, int c, size_t n);

// 在buf中查找第一个不等于byte的字节并返回其索引 如果找不到则返回bufsize
size_t memuniq(void *buf, size_t bufsize, uint8_t byte);