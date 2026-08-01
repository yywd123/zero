#pragma once

/* 从当前进程复制字节；用户地址不可访问时返回 -EFAULT，不触发内核 panic。 */
int copy_from_user(void *destination, const void *source, size_t size);
/* 向当前进程复制字节；用户地址不可访问时返回 -EFAULT，不触发内核 panic。 */
int copy_to_user(void *destination, const void *source, size_t size);

#ifdef ZERO_HOST_TEST
typedef struct user_copy_test_backend {
	int (*copy_from)(void *destination, const void *source, size_t size);
	int (*copy_to)(void *destination, const void *source, size_t size);
} user_copy_test_backend_t;
void user_copy_set_test_backend(const user_copy_test_backend_t *backend);
#endif
