/*
 * 原子操作薄封装
 *
 * 每个操作都要指定顺序 说明其与前后读写的先后关系
 *
 * - RELAXED：其他cpu不会看到操作到一半的结果 但不管前后的读写顺序
 * - ACQUIRE：本次操作完成后 才能进行后面的读写
 * - RELEASE：前面的读写完成后 才能进行本次操作
 * - ACQ_REL：同时约束前后 前面的先完成 后面的再开始
 * - SEQ_CST：最严格 所有cpu看到这类操作的先后顺序都一样
 *
 * compare_exchange_weak在失败时会把当前值写入 *expected
 * 它偶尔会无故失败 所以必须放在循环中重试
 * 失败时的顺序不能是RELEASE/ACQ_REL 也不能比成功时更严格
 *
 * 详见 doc/learning/smp-and-tlb.md
 */
#pragma once

typedef enum {
	ATOMIC_RELAXED = __ATOMIC_RELAXED,
	ATOMIC_ACQUIRE = __ATOMIC_ACQUIRE,
	ATOMIC_RELEASE = __ATOMIC_RELEASE,
	ATOMIC_ACQ_REL = __ATOMIC_ACQ_REL,
	ATOMIC_SEQ_CST = __ATOMIC_SEQ_CST,
} atomic_memory_order_t;

#define atomic_load(ptr, order) \
	__atomic_load_n((ptr), (order))

#define atomic_store(ptr, value, order) \
	__atomic_store_n((ptr), (value), (order))

#define atomic_fetch_add(ptr, value, order) \
	__atomic_fetch_add((ptr), (value), (order))

#define atomic_add_fetch(ptr, value, order) \
	__atomic_add_fetch((ptr), (value), (order))

#define atomic_fetch_or(ptr, value, order) \
	__atomic_fetch_or((ptr), (value), (order))

#define atomic_sub_fetch(ptr, value, order) \
	__atomic_sub_fetch((ptr), (value), (order))

#define atomic_compare_exchange_weak(ptr, expected, desired, success_order, \
	failure_order) \
	__atomic_compare_exchange_n((ptr), (expected), (desired), true, \
		(success_order), (failure_order))

#define atomic_compare_exchange_strong(ptr, expected, desired, success_order, \
	failure_order) \
	__atomic_compare_exchange_n((ptr), (expected), (desired), false, \
		(success_order), (failure_order))
