#pragma once

/* 从当前进程复制字节；用户地址不可访问时返回 -EFAULT，不触发内核 panic。 */
int copy_from_user(void *destination, const void *source, size_t size);
/* 向当前进程复制字节；用户地址不可访问时返回 -EFAULT，不触发内核 panic。 */
int copy_to_user(void *destination, const void *source, size_t size);
