#pragma once

#include <mm/memory_object.h>

#include <stddef.h>
#include <stdint.h>

/*
 * Root 终止自述的 Kernel 侧 owner。
 *
 * Kernel 只做三件事：持有 bootstrap 时建好的 object、按 root 写的 size 读一次内容、
 * 把字节原样交给 terminal dump。它不解析、不格式化、不校验文本词法，也不据内容改变
 * terminal reason 或停止语义。
 */

/* 绑定唯一槽位。object 由调用方持有引用，本模块自己再取一份。 */
int root_report_bind(memory_object_t *object, size_t capacity);

/* 已冻结内容长度；0 表示未绑定、未提交或 size 非法。 */
size_t root_report_size(void);

/* 从文本起点 offset 处复制最多 length 字节，返回实际复制字节数。 */
size_t root_report_read(size_t offset, void *out, size_t length);
